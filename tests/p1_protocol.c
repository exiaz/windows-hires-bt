/* Extend the pinned upstream simulator without maintaining a second peer. */
#include "test_loopback.c"
#include "avdtp_media.h"

int g_checks, g_failures;

int main(void)
{
    harness h;
    setup(&h, NULL);
    h.sink.ldac.freq = LDAC_FREQ_48000;
    CHECK_EQ(avdtp_src_connect(&h.src), 0);
    pump(&h);
    CHECK_EQ(h.src.state, AVDTP_SRC_STREAMING);
    CHECK_EQ(h.src.config.sample_rate, 48000);
    avdtp_src_disconnected(&h.src);
    CHECK_EQ(h.media_closed, 1);

    sim_sink_init(&h.sink, sink_send, &h);
    h.sink.ldac.freq = LDAC_FREQ_96000;
    CHECK_EQ(avdtp_src_connect(&h.src), 0);
    pump(&h);
    CHECK_EQ(h.src.state, AVDTP_SRC_STREAMING);
    CHECK_EQ(h.src.config.sample_rate, 96000);
    avdtp_src_disconnected(&h.src);

    sim_sink_init(&h.sink, sink_send, &h);
    h.sink.ldac.cm = 0;
    CHECK_EQ(avdtp_src_connect(&h.src), 0);
    pump(&h);
    CHECK_EQ(h.src.state, AVDTP_SRC_STREAMING);
    CHECK_EQ(h.src.config.codec, A2DP_SEL_SBC);
    CHECK_EQ(avdtp_src_close(&h.src), 0);
    pump(&h);
    CHECK_EQ(h.src.state, AVDTP_SRC_IDLE);

    avdtp_media_stream rtp;
    uint8_t out[14], payload = 0;
    avdtp_media_init(&rtp, 1);
    rtp.seq = UINT16_MAX;
    rtp.timestamp = UINT32_MAX - 255;
    CHECK_EQ(avdtp_media_packet(&rtp, out, 13, &payload, 1, 1, 256), 0);
    CHECK_EQ(rtp.seq, UINT16_MAX);
    CHECK_EQ(rtp.timestamp, UINT32_MAX - 255);
    CHECK_EQ(avdtp_media_packet(&rtp, out, 14, &payload, 1, 1, 256), 14);
    CHECK_EQ(rtp.seq, 0);
    CHECK_EQ(rtp.timestamp, 0);
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures != 0;
}
