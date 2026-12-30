#include "service_host.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {

constexpr wchar_t kServiceName[] = L"WindowsHiResBtSvc";

HANDLE g_stop_event = nullptr;
SERVICE_STATUS_HANDLE g_status_handle = nullptr;
SERVICE_STATUS g_service_status{};
whbt::ServiceHost* g_host = nullptr;
whbt::ServiceHostOptions g_startup_opts{};

std::wstring widen_utf8(const char* text) {
    if (!text || !text[0]) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (needed <= 1) return {};
    std::wstring out(static_cast<size_t>(needed - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, out.data(), needed);
    return out;
}

void report_service_status(DWORD state, DWORD exit_code = NO_ERROR, DWORD wait_hint = 0) {
    if (!g_status_handle) return;
    g_service_status.dwCurrentState = state;
    g_service_status.dwWin32ExitCode = exit_code;
    g_service_status.dwWaitHint = wait_hint;
    if (state == SERVICE_RUNNING) {
        g_service_status.dwControlsAccepted =
            SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_POWEREVENT;
    } else {
        g_service_status.dwControlsAccepted = 0;
    }
    SetServiceStatus(g_status_handle, &g_service_status);
}

DWORD WINAPI service_ctrl_handler(DWORD control, DWORD event_type, LPVOID, LPVOID) {
    switch (control) {
        case SERVICE_CONTROL_STOP:
        case SERVICE_CONTROL_SHUTDOWN:
            report_service_status(SERVICE_STOP_PENDING, NO_ERROR, 3000u);
            if (g_stop_event) SetEvent(g_stop_event);
            return NO_ERROR;

        case SERVICE_CONTROL_POWEREVENT:
            if (g_host) {
                if (event_type == PBT_APMSUSPEND) {
                    g_host->on_power_suspend();
                } else if (event_type == PBT_APMRESUMEAUTOMATIC || event_type == PBT_APMRESUMESUSPEND) {
                    g_host->on_power_resume();
                }
            }
            return NO_ERROR;

        case SERVICE_CONTROL_INTERROGATE:
            return NO_ERROR;

        default:
            return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

void WINAPI service_main(DWORD, LPWSTR*) {
    g_service_status = {};
    g_service_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status_handle = RegisterServiceCtrlHandlerExW(kServiceName, service_ctrl_handler, nullptr);
    if (!g_status_handle) return;

    report_service_status(SERVICE_START_PENDING, NO_ERROR, 3000u);
    g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stop_event) {
        report_service_status(SERVICE_STOPPED, GetLastError());
        return;
    }

    whbt::ServiceHost host;
    g_host = &host;
    whbt::ServiceHostOptions opts = g_startup_opts;
    opts.start_ipc = true;
    opts.start_background_loop = true;
    opts.realtime_pacing = true;
    opts.allow_deferred_audio = true;

    std::string err;
    if (!host.start(opts, err)) {
        g_host = nullptr;
        CloseHandle(g_stop_event);
        g_stop_event = nullptr;
        report_service_status(SERVICE_STOPPED, ERROR_GEN_FAILURE);
        return;
    }

    report_service_status(SERVICE_RUNNING);
    WaitForSingleObject(g_stop_event, INFINITE);

    report_service_status(SERVICE_STOP_PENDING, NO_ERROR, 3000u);
    host.stop();
    g_host = nullptr;
    CloseHandle(g_stop_event);
    g_stop_event = nullptr;
    report_service_status(SERVICE_STOPPED);
}

BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
        if (g_stop_event) SetEvent(g_stop_event);
        return TRUE;
    }
    return FALSE;
}

void print_usage() {
    std::fprintf(
        stderr,
        "Usage: whbt_svc [--console] [--sim] [--audio sim|loopback|none|wav:PATH] [--endpoint NAME]\n"
        "                [--loop] [--pipe \\\\.\\pipe\\Name] [--prefs PATH] [--no-persist]\n"
        "  --console          Run interactively instead of connecting to Windows SCM.\n"
        "  --sim              Use offline simulated A2DP transport (no kernel driver required).\n"
        "  --audio MODE       Audio feed: sim (tone), loopback (live WASAPI), none, or wav:PATH.\n"
        "  --endpoint NAME    Optional render endpoint substring for --audio loopback.\n"
        "  --loop             Loop WAV file input continuously.\n"
        "  --pipe NAME        Override local Named Pipe endpoint.\n"
        "  --prefs PATH       Override per-device preferences file path.\n"
        "  --no-persist       Keep preferences in memory only.\n");
}

} // namespace

int main(int argc, char** argv) {
    bool console_mode = false;
    whbt::ServiceHostOptions opts{};

    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strcmp(arg, "--console") == 0) {
            console_mode = true;
        } else if (std::strcmp(arg, "--sim") == 0) {
            opts.simulated = true;
        } else if (std::strcmp(arg, "--no-persist") == 0) {
            opts.persist_prefs = false;
        } else if (std::strcmp(arg, "--loop") == 0) {
            opts.wav_loop = true;
        } else if (std::strcmp(arg, "--audio") == 0 && i + 1 < argc) {
            const char* mode = argv[++i];
            if (std::strcmp(mode, "sim") == 0) {
                opts.audio_mode = whbt::AudioFeedMode::SimulatedTone;
            } else if (std::strcmp(mode, "loopback") == 0) {
                opts.audio_mode = whbt::AudioFeedMode::WasapiLoopback;
            } else if (std::strcmp(mode, "none") == 0) {
                opts.audio_mode = whbt::AudioFeedMode::None;
            } else if (std::strncmp(mode, "wav:", 4) == 0 && mode[4] != '\0') {
                opts.audio_mode = whbt::AudioFeedMode::WavFile;
                opts.wav_path = widen_utf8(mode + 4);
            } else {
                std::fprintf(stderr, "Invalid --audio value: %s\n", mode);
                print_usage();
                return 1;
            }
        } else if (std::strcmp(arg, "--endpoint") == 0 && i + 1 < argc) {
            opts.audio_endpoint_match = argv[++i];
        } else if (std::strcmp(arg, "--pipe") == 0 && i + 1 < argc) {
            opts.pipe_name = widen_utf8(argv[++i]);
        } else if (std::strcmp(arg, "--prefs") == 0 && i + 1 < argc) {
            opts.prefs_path = widen_utf8(argv[++i]);
        } else if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
            print_usage();
            return 0;
        } else {
            std::fprintf(stderr, "Unknown argument: %s\n", arg);
            print_usage();
            return 1;
        }
    }

    if (!console_mode) {
        g_startup_opts = opts;
        SERVICE_TABLE_ENTRYW table[] = {
            {const_cast<LPWSTR>(kServiceName), service_main},
            {nullptr, nullptr}
        };
        if (!StartServiceCtrlDispatcherW(table)) {
            const DWORD err = GetLastError();
            if (err == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) {
                std::fprintf(stderr, "whbt_svc is a Windows service. Use --console [--sim] for interactive mode.\n");
                print_usage();
            } else {
                std::fprintf(stderr, "StartServiceCtrlDispatcherW failed (error %lu)\n", err);
            }
            return 1;
        }
        return 0;
    }

    g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stop_event) {
        std::fprintf(stderr, "Failed creating stop event\n");
        return 1;
    }
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    whbt::ServiceHost host;
    std::string err;
    if (!host.start(opts, err)) {
        std::fprintf(stderr, "ServiceHost failed to start: %s\n", err.c_str());
        CloseHandle(g_stop_event);
        g_stop_event = nullptr;
        return 1;
    }

    std::printf("WindowsHiResBtSvc running in console mode (%s). Press Ctrl+C to stop.\n",
                opts.simulated ? "SIMULATED A2DP" : "LIVE READ-ONLY/DRIVER");
    std::fflush(stdout);

    WaitForSingleObject(g_stop_event, INFINITE);
    host.stop();
    CloseHandle(g_stop_event);
    g_stop_event = nullptr;
    return 0;
}
