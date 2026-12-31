#include "audio_capture.h"

#include <windows.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <thread>

namespace whbt {
namespace {

std::string narrow_utf8(const wchar_t* wide) {
    if (!wide || !wide[0]) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string out(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), needed, nullptr, nullptr);
    return out;
}

std::string to_lower_ascii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline float sanitize_sample(float v) noexcept {
    if (!std::isfinite(v)) return 0.0f;
    if (v > 1.0f) return 1.0f;
    if (v < -1.0f) return -1.0f;
    return v;
}

bool is_wave_format_float(const WAVEFORMATEX* fmt) noexcept {
    if (!fmt) return false;
    if (fmt->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (fmt->wFormatTag == WAVE_FORMAT_EXTENSIBLE && fmt->cbSize >= 22u) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(fmt);
        return IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE;
    }
    return false;
}

class ComInitGuard {
public:
    ComInitGuard() noexcept {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == S_OK || hr == S_FALSE) {
            uninit_ = true;
            ok_ = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            ok_ = true;
        }
    }
    ~ComInitGuard() {
        if (uninit_) CoUninitialize();
    }
    bool ok() const noexcept { return ok_; }

private:
    bool ok_ = false;
    bool uninit_ = false;
};

template <typename T>
void safe_release(T*& p) noexcept {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

std::string get_device_id(IMMDevice* dev) {
    if (!dev) return {};
    LPWSTR raw = nullptr;
    if (FAILED(dev->GetId(&raw)) || !raw) return {};
    std::string id = narrow_utf8(raw);
    CoTaskMemFree(raw);
    return id;
}

std::string get_device_string(IMMDevice* dev, const PROPERTYKEY& key) {
    if (!dev) return {};
    IPropertyStore* props = nullptr;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, &props)) || !props) return {};
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::string text;
    if (SUCCEEDED(props->GetValue(key, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) {
        text = narrow_utf8(pv.pwszVal);
    }
    PropVariantClear(&pv);
    props->Release();
    return text;
}

// Tracks default console endpoint changes from Windows Audio Engine.
class EndpointNotifyClient final : public IMMNotificationClient {
public:
    std::atomic<bool> default_changed{false};
    std::atomic<bool> device_state_changed{false};

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(++ref_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = static_cast<ULONG>(--ref_);
        if (n == 0u) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, VOID** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        device_state_changed.store(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        device_state_changed.store(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) {
            default_changed.store(true);
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    std::atomic<long> ref_{1};
};

} // namespace

void classify_endpoint_name(const std::string& friendly_name,
                            bool& out_is_bluetooth,
                            bool& out_is_hfp,
                            const std::string& enumerator) noexcept {
    const std::string low = to_lower_ascii(friendly_name);
    const std::string bus = to_lower_ascii(enumerator);
    out_is_hfp = (bus == "bthhfenum") ||
                 (low.find("hands-free") != std::string::npos) ||
                 (low.find("handsfree") != std::string::npos) ||
                 (low.find(" ag audio") != std::string::npos) ||
                 (low.find("hfp") != std::string::npos);
    out_is_bluetooth = out_is_hfp || (bus.rfind("bth", 0) == 0) ||
                       (low.find("bluetooth") != std::string::npos) ||
                       (low.find("stereo") != std::string::npos &&
                        (low.find("headphones") != std::string::npos ||
                         low.find("headset") != std::string::npos ||
                         low.find("earbuds") != std::string::npos ||
                         low.find("buds") != std::string::npos)) ||
                       (low.find("whbt") != std::string::npos) ||
                       (low.find("ldac") != std::string::npos) ||
                       (low.find("a2dp") != std::string::npos);
}

bool enumerate_render_endpoints_readonly(std::vector<AudioEndpointInfo>& out_endpoints,
                                         std::string& error) {
    out_endpoints.clear();
    ComInitGuard com;
    if (!com.ok()) {
        error = "CoInitializeEx failed";
        return false;
    }

    IMMDeviceEnumerator* en = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en));
    if (FAILED(hr) || !en) {
        error = "MMDeviceEnumerator unavailable";
        return false;
    }

    std::string def_console_id;
    std::string def_comm_id;
    {
        IMMDevice* def = nullptr;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &def)) && def) {
            def_console_id = get_device_id(def);
            def->Release();
        }
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eCommunications, &def)) && def) {
            def_comm_id = get_device_id(def);
            def->Release();
        }
    }

    IMMDeviceCollection* col = nullptr;
    hr = en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col);
    if (FAILED(hr) || !col) {
        en->Release();
        error = "EnumAudioEndpoints failed";
        return false;
    }

    UINT count = 0;
    (void)col->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        IMMDevice* dev = nullptr;
        if (FAILED(col->Item(i, &dev)) || !dev) continue;

        AudioEndpointInfo info{};
        info.id = get_device_id(dev);
        info.friendly_name = get_device_string(dev, PKEY_Device_FriendlyName);
        info.is_default_console = (!def_console_id.empty() && info.id == def_console_id);
        info.is_default_communications = (!def_comm_id.empty() && info.id == def_comm_id);
        classify_endpoint_name(info.friendly_name, info.is_bluetooth, info.is_hfp_handsfree,
                               get_device_string(dev, PKEY_Device_EnumeratorName));

        IAudioClient* client = nullptr;
        if (SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                    reinterpret_cast<void**>(&client))) && client) {
            WAVEFORMATEX* fmt = nullptr;
            if (SUCCEEDED(client->GetMixFormat(&fmt)) && fmt) {
                info.mix_sample_rate = fmt->nSamplesPerSec;
                info.mix_channels = fmt->nChannels;
                info.mix_bits_per_sample = fmt->wBitsPerSample;
                info.mix_is_float = is_wave_format_float(fmt);
                CoTaskMemFree(fmt);
            }
            client->Release();
        }
        dev->Release();
        out_endpoints.push_back(std::move(info));
    }

    col->Release();
    en->Release();
    return true;
}

void normalize_to_stereo_f32(const uint8_t* src,
                             size_t frames,
                             uint16_t in_channels,
                             uint16_t bits_per_sample,
                             bool is_float,
                             bool is_silent_flag,
                             std::vector<float>& out_stereo) {
    if (frames == 0u) return;
    const size_t base = out_stereo.size();
    out_stereo.resize(base + frames * 2u, 0.0f);
    if (is_silent_flag || !src || in_channels == 0u) return;

    const size_t bps = bits_per_sample / 8u;
    if (bps != 2u && bps != 3u && bps != 4u) return;
    if (is_float && bps != 4u) return;

    auto decode_sample = [&](const uint8_t* p) -> float {
        if (is_float) {
            float v = 0.0f;
            std::memcpy(&v, p, sizeof(float));
            return sanitize_sample(v);
        }
        if (bps == 2u) {
            int16_t s = 0;
            std::memcpy(&s, p, sizeof(int16_t));
            return static_cast<float>(s) * (1.0f / 32768.0f);
        }
        if (bps == 3u) {
            const uint32_t raw = static_cast<uint32_t>(p[0]) |
                                 (static_cast<uint32_t>(p[1]) << 8) |
                                 (static_cast<uint32_t>(p[2]) << 16);
            const int32_t s = static_cast<int32_t>(raw << 8) >> 8;
            return static_cast<float>(s) * (1.0f / 8388608.0f);
        }
        int32_t s = 0;
        std::memcpy(&s, p, sizeof(int32_t));
        return static_cast<float>(static_cast<double>(s) * (1.0 / 2147483648.0));
    };

    const size_t stride = static_cast<size_t>(in_channels) * bps;
    for (size_t f = 0; f < frames; ++f) {
        const uint8_t* frame_ptr = src + f * stride;
        const float l = decode_sample(frame_ptr);
        const float r = (in_channels >= 2u) ? decode_sample(frame_ptr + bps) : l;
        out_stereo[base + f * 2u] = l;
        out_stereo[base + f * 2u + 1u] = r;
    }
}

// ---- WasapiLoopbackSource -------------------------------------------------

struct WasapiLoopbackSource::Impl {
    ComInitGuard com;
    IMMDeviceEnumerator* enumerator = nullptr;
    EndpointNotifyClient* notify = nullptr;
    IAudioClient* client = nullptr;
    IAudioCaptureClient* capture = nullptr;
    WAVEFORMATEX* mix_fmt = nullptr;
    bool is_float = false;
    bool is_hfp = false;
    std::string endpoint_id;
    std::string endpoint_name;

    ~Impl() {
        release_stream();
        if (enumerator && notify) {
            (void)enumerator->UnregisterEndpointNotificationCallback(notify);
        }
        safe_release(notify);
        safe_release(enumerator);
    }

    void release_stream() {
        if (client) (void)client->Stop();
        safe_release(capture);
        safe_release(client);
        if (mix_fmt) {
            CoTaskMemFree(mix_fmt);
            mix_fmt = nullptr;
        }
    }

    bool open_endpoint(const std::string& match, const std::string& exclude_id, std::string& error) {
        release_stream();
        if (!enumerator) {
            error = "MMDeviceEnumerator not initialized";
            return false;
        }

        IMMDevice* dev = nullptr;
        if (match.empty()) {
            const HRESULT hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &dev);
            if (FAILED(hr) || !dev) {
                error = "No default active Windows render endpoint";
                return false;
            }
        } else {
            IMMDeviceCollection* col = nullptr;
            if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) || !col) {
                error = "EnumAudioEndpoints failed";
                return false;
            }
            const std::string match_low = to_lower_ascii(match);
            UINT count = 0;
            (void)col->GetCount(&count);
            for (UINT i = 0; i < count; ++i) {
                IMMDevice* cand = nullptr;
                if (FAILED(col->Item(i, &cand)) || !cand) continue;
                const std::string id = get_device_id(cand);
                const std::string fname = get_device_string(cand, PKEY_Device_FriendlyName);
                const std::string fname_low = to_lower_ascii(fname);
                if ((!exclude_id.empty() && id == exclude_id)) {
                    cand->Release();
                    continue;
                }
                if (id == match || fname_low.find(match_low) != std::string::npos) {
                    dev = cand;
                    break;
                }
                cand->Release();
            }
            col->Release();
            if (!dev) {
                error = "No matching render endpoint for '" + match + "'";
                return false;
            }
        }

        const std::string id = get_device_id(dev);
        if (!exclude_id.empty() && id == exclude_id) {
            dev->Release();
            error = "Refusing loopback on excluded self-render endpoint (loopback guard)";
            return false;
        }

        const std::string fname = get_device_string(dev, PKEY_Device_FriendlyName);
        bool is_bt = false;
        bool is_hfp_ep = false;
        classify_endpoint_name(fname, is_bt, is_hfp_ep, get_device_string(dev, PKEY_Device_EnumeratorName));

        HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                   reinterpret_cast<void**>(&client));
        dev->Release();
        if (FAILED(hr) || !client) {
            error = "IAudioClient activation failed";
            return false;
        }

        hr = client->GetMixFormat(&mix_fmt);
        if (FAILED(hr) || !mix_fmt) {
            release_stream();
            error = "IAudioClient::GetMixFormat failed";
            return false;
        }
        is_float = is_wave_format_float(mix_fmt);

        // 50 ms shared-mode loopback buffer (500,000 * 100 ns units).
        hr = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK,
            500000,
            0,
            mix_fmt,
            nullptr);
        if (FAILED(hr)) {
            release_stream();
            error = "IAudioClient::Initialize loopback failed";
            return false;
        }

        hr = client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(&capture));
        if (FAILED(hr) || !capture) {
            release_stream();
            error = "IAudioCaptureClient service unavailable";
            return false;
        }

        hr = client->Start();
        if (FAILED(hr)) {
            release_stream();
            error = "IAudioClient::Start failed";
            return false;
        }

        endpoint_id = id;
        endpoint_name = fname;
        is_hfp = is_hfp_ep;
        if (notify) {
            notify->default_changed.store(false);
            notify->device_state_changed.store(false);
        }
        return true;
    }
};

WasapiLoopbackSource::WasapiLoopbackSource(std::string endpoint_match, std::string exclude_endpoint_id)
    : endpoint_match_(std::move(endpoint_match)),
      exclude_endpoint_id_(std::move(exclude_endpoint_id)) {}

WasapiLoopbackSource::~WasapiLoopbackSource() {
    close();
}

bool WasapiLoopbackSource::open(std::string& error) {
    close();
    auto next = std::make_unique<Impl>();
    if (!next->com.ok()) {
        error = "CoInitializeEx failed";
        return false;
    }
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                  __uuidof(IMMDeviceEnumerator),
                                  reinterpret_cast<void**>(&next->enumerator));
    if (FAILED(hr) || !next->enumerator) {
        error = "MMDeviceEnumerator unavailable";
        return false;
    }
    next->notify = new EndpointNotifyClient();
    (void)next->enumerator->RegisterEndpointNotificationCallback(next->notify);

    if (!next->open_endpoint(endpoint_match_, exclude_endpoint_id_, error)) {
        return false;
    }
    impl_ = std::move(next);
    return true;
}

void WasapiLoopbackSource::close() {
    impl_.reset();
}

bool WasapiLoopbackSource::is_open() const noexcept {
    return impl_ && impl_->client && impl_->capture && impl_->mix_fmt;
}

uint32_t WasapiLoopbackSource::sample_rate() const noexcept {
    return (impl_ && impl_->mix_fmt) ? impl_->mix_fmt->nSamplesPerSec : 0u;
}

std::string WasapiLoopbackSource::description() const {
    if (!is_open()) return "WASAPI loopback (closed)";
    return "WASAPI loopback '" + impl_->endpoint_name + "' (" +
           std::to_string(impl_->mix_fmt->nSamplesPerSec) + " Hz, " +
           std::to_string(impl_->mix_fmt->nChannels) + " ch, " +
           std::to_string(impl_->mix_fmt->wBitsPerSample) + "-bit" +
           (impl_->is_float ? " float)" : " PCM)");
}

std::string WasapiLoopbackSource::endpoint_name() const {
    return impl_ ? impl_->endpoint_name : std::string{};
}

bool WasapiLoopbackSource::is_hfp_active() const noexcept {
    return impl_ ? impl_->is_hfp : false;
}

bool WasapiLoopbackSource::read_frames(std::vector<float>& out_stereo, uint32_t wait_ms) {
    if (!is_open()) return false;

    // Rebind seamlessly if the default console output changed.
    if (endpoint_match_.empty() && impl_->notify && impl_->notify->default_changed.exchange(false)) {
        std::string ignore;
        if (!impl_->open_endpoint(endpoint_match_, exclude_endpoint_id_, ignore)) {
            return false;
        }
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(wait_ms);
    for (;;) {
        UINT32 packet_frames = 0;
        const HRESULT hr = impl_->capture->GetNextPacketSize(&packet_frames);
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
            std::string ignore;
            if (!impl_->open_endpoint(endpoint_match_, exclude_endpoint_id_, ignore)) {
                return false;
            }
            return true;
        }
        if (FAILED(hr)) return false;
        if (packet_frames > 0u) break;
        if (wait_ms == 0u || std::chrono::steady_clock::now() >= deadline) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    for (int iter = 0; iter < 16; ++iter) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        const HRESULT hr = impl_->capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (hr == AUDCLNT_S_BUFFER_EMPTY) break;
        if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
            std::string ignore;
            return impl_->open_endpoint(endpoint_match_, exclude_endpoint_id_, ignore);
        }
        if (FAILED(hr)) return false;

        normalize_to_stereo_f32(
            data,
            frames,
            impl_->mix_fmt->nChannels,
            impl_->mix_fmt->wBitsPerSample,
            impl_->is_float,
            (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0u,
            out_stereo);
        (void)impl_->capture->ReleaseBuffer(frames);

        UINT32 next = 0;
        if (FAILED(impl_->capture->GetNextPacketSize(&next)) || next == 0u) break;
    }
    return true;
}

void WasapiLoopbackSource::flush() {
    if (!is_open()) return;
    BYTE* data = nullptr;
    UINT32 frames = 0;
    DWORD flags = 0;
    for (int i = 0; i < 64; ++i) {
        if (impl_->capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr) != S_OK) break;
        (void)impl_->capture->ReleaseBuffer(frames);
    }
}

// ---- WavFileAudioSource ---------------------------------------------------

struct WavFileAudioSource::Impl {
    std::ifstream file;
    uint32_t sample_rate = 0;
    uint16_t channels = 0;
    uint16_t bits_per_sample = 0;
    bool is_float = false;
    uint64_t data_offset = 0;
    uint64_t data_bytes = 0;
    uint64_t bytes_read = 0;
    uint64_t frames_delivered = 0;
    bool clock_started = false;
    std::chrono::steady_clock::time_point start_time{};
};

WavFileAudioSource::WavFileAudioSource(std::wstring path, bool realtime_pace, bool loop)
    : path_(std::move(path)), realtime_pace_(realtime_pace), loop_(loop) {}

WavFileAudioSource::~WavFileAudioSource() {
    close();
}

bool WavFileAudioSource::open(std::string& error) {
    close();
    auto next = std::make_unique<Impl>();
    next->file.open(path_, std::ios::binary);
    if (!next->file.is_open()) {
        error = "Failed opening WAV file";
        return false;
    }

    uint8_t riff[12]{};
    next->file.read(reinterpret_cast<char*>(riff), sizeof(riff));
    if (!next->file || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) {
        error = "Invalid RIFF/WAVE header";
        return false;
    }

    bool got_fmt = false;
    bool got_data = false;
    while (next->file && (!got_fmt || !got_data)) {
        uint8_t chdr[8]{};
        next->file.read(reinterpret_cast<char*>(chdr), sizeof(chdr));
        if (!next->file) break;
        const uint32_t chunk_sz =
            static_cast<uint32_t>(chdr[4]) | (static_cast<uint32_t>(chdr[5]) << 8) |
            (static_cast<uint32_t>(chdr[6]) << 16) | (static_cast<uint32_t>(chdr[7]) << 24);

        if (std::memcmp(chdr, "fmt ", 4) == 0 && chunk_sz >= 16u && chunk_sz <= 1024u) {
            std::vector<uint8_t> fmt(chunk_sz);
            next->file.read(reinterpret_cast<char*>(fmt.data()), static_cast<std::streamsize>(chunk_sz));
            if (!next->file) break;
            const uint16_t tag = static_cast<uint16_t>(fmt[0] | (fmt[1] << 8));
            next->channels = static_cast<uint16_t>(fmt[2] | (fmt[3] << 8));
            next->sample_rate = static_cast<uint32_t>(fmt[4]) | (static_cast<uint32_t>(fmt[5]) << 8) |
                                (static_cast<uint32_t>(fmt[6]) << 16) | (static_cast<uint32_t>(fmt[7]) << 24);
            next->bits_per_sample = static_cast<uint16_t>(fmt[14] | (fmt[15] << 8));
            if (tag == 1u) {
                next->is_float = false;
            } else if (tag == 3u) {
                next->is_float = true;
            } else if (tag == 0xFFFEu && chunk_sz >= 40u) {
                GUID sub{};
                std::memcpy(&sub, fmt.data() + 24u, sizeof(GUID));
                next->is_float = (IsEqualGUID(sub, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) != FALSE);
                if (!next->is_float && !IsEqualGUID(sub, KSDATAFORMAT_SUBTYPE_PCM)) {
                    error = "Unsupported WAVEFORMATEXTENSIBLE subformat";
                    return false;
                }
            } else {
                error = "Unsupported WAV format tag";
                return false;
            }
            got_fmt = true;
        } else if (std::memcmp(chdr, "data", 4) == 0) {
            next->data_offset = static_cast<uint64_t>(next->file.tellg());
            next->data_bytes = chunk_sz;
            got_data = true;
            break;
        } else {
            next->file.seekg(static_cast<std::streamoff>(chunk_sz), std::ios::cur);
        }
        if (chunk_sz & 1u) next->file.seekg(1, std::ios::cur);
    }

    if (!got_fmt || !got_data || next->sample_rate == 0u || next->channels == 0u ||
        (next->bits_per_sample != 16u && next->bits_per_sample != 24u && next->bits_per_sample != 32u)) {
        error = "Incomplete or unsupported WAV parameters";
        return false;
    }

    next->file.seekg(static_cast<std::streamoff>(next->data_offset), std::ios::beg);
    impl_ = std::move(next);
    return true;
}

void WavFileAudioSource::close() {
    impl_.reset();
}

bool WavFileAudioSource::is_open() const noexcept {
    return impl_ && impl_->file.is_open();
}

uint32_t WavFileAudioSource::sample_rate() const noexcept {
    return impl_ ? impl_->sample_rate : 0u;
}

std::string WavFileAudioSource::description() const {
    if (!impl_) return "WAV source (closed)";
    return "WAV file (" + std::to_string(impl_->sample_rate) + " Hz, " +
           std::to_string(impl_->channels) + " ch, " +
           std::to_string(impl_->bits_per_sample) + "-bit" +
           (impl_->is_float ? " float)" : " PCM)");
}

std::string WavFileAudioSource::endpoint_name() const {
    return "WAV File Feed";
}

bool WavFileAudioSource::read_frames(std::vector<float>& out_stereo, uint32_t wait_ms) {
    if (!is_open()) return false;
    const size_t frame_bytes = static_cast<size_t>(impl_->channels) * (impl_->bits_per_sample / 8u);
    if (frame_bytes == 0u) return false;

    size_t want_frames = static_cast<size_t>(
        (static_cast<uint64_t>(impl_->sample_rate) * (std::max)(wait_ms, uint32_t{10})) / 1000ull);
    if (realtime_pace_) {
        const auto now = std::chrono::steady_clock::now();
        if (!impl_->clock_started) {
            impl_->clock_started = true;
            impl_->start_time = now;
            want_frames = static_cast<size_t>((static_cast<uint64_t>(impl_->sample_rate) * 10ull) / 1000ull);
        } else {
            const uint64_t elapsed_ns = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(now - impl_->start_time).count());
            const uint64_t target = (elapsed_ns / 1000000000ull) * impl_->sample_rate +
                                    ((elapsed_ns % 1000000000ull) * impl_->sample_rate) / 1000000000ull;
            if (target <= impl_->frames_delivered) return true;
            const uint64_t max_burst = (static_cast<uint64_t>(impl_->sample_rate) * 40ull) / 1000ull;
            want_frames = static_cast<size_t>((std::min)(target - impl_->frames_delivered, max_burst));
        }
    }

    if (want_frames == 0u) return true;

    const uint64_t remaining_bytes =
        (impl_->data_bytes > impl_->bytes_read) ? (impl_->data_bytes - impl_->bytes_read) : 0ull;
    if (remaining_bytes < frame_bytes) {
        if (!loop_) return false;
        impl_->file.clear();
        impl_->file.seekg(static_cast<std::streamoff>(impl_->data_offset), std::ios::beg);
        impl_->bytes_read = 0ull;
    }

    const uint64_t avail_frames = (impl_->data_bytes - impl_->bytes_read) / frame_bytes;
    const size_t take = static_cast<size_t>((std::min)(static_cast<uint64_t>(want_frames), avail_frames));
    if (take == 0u) return false;

    std::vector<uint8_t> raw(take * frame_bytes);
    impl_->file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()));
    const size_t got_bytes = static_cast<size_t>(impl_->file.gcount());
    const size_t got_frames = got_bytes / frame_bytes;
    if (got_frames == 0u) return false;

    impl_->bytes_read += got_frames * frame_bytes;
    impl_->frames_delivered += got_frames;
    normalize_to_stereo_f32(
        raw.data(), got_frames, impl_->channels, impl_->bits_per_sample,
        impl_->is_float, false, out_stereo);
    return true;
}

void WavFileAudioSource::flush() {
    if (!impl_) return;
    impl_->clock_started = false;
    impl_->frames_delivered = 0u;
}

// ---- MmcssProAudioGuard ---------------------------------------------------

MmcssProAudioGuard::MmcssProAudioGuard() noexcept {
    DWORD task_idx = 0;
    handle_ = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);
}

MmcssProAudioGuard::~MmcssProAudioGuard() {
    if (handle_) {
        (void)AvRevertMmThreadCharacteristics(handle_);
        handle_ = nullptr;
    }
}

} // namespace whbt
