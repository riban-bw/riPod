/* Bluetooth audio through the Pico LiPo 2 XL W's RM2 module (CYW43439): an
 * A2DP source that streams the player's output to headphones or a speaker
 * as SBC. bt_init() also starts the CYW43 driver, which the board needs for
 * VBUS sense (WL_GPIO2).
 *
 * BTstack runs from the CYW43 async context (pico_cyw43_arch_lwip_threadsafe_background,
 * shared with lwIP for Wi-Fi Sync), i.e. in a low-priority interrupt on core 0. The bt_* calls
 * come from the UI loop on core 0 and take the same lock. A 10 ms BTstack
 * timer pulls PCM out of the audio ring (audio_pull), encodes it to SBC and
 * sends it when the link is ready, following BTstack's a2dp_source_demo.
 *
 * AVRCP: as target, the headset's play/pause/next/previous/seek buttons are
 * queued for the UI loop (bt_command) and the headset can read the track
 * metadata and play status. As controller, the player sets the headset's
 * absolute volume and follows changes made on the headset, if the headset
 * supports it (bt_abs_volume); otherwise volume stays in software.
 *
 * Not implemented: headset-initiated reconnection (the player always
 * initiates), AVRCP browsing and cover art. */
#include <stdio.h>
#include <string.h>
#include "audio_sink.h"
#include "btstack.h"
#include "config.h"
#include "hal.h"
#include "pico/cyw43_arch.h"
#include "target.h"

#define INQUIRY_1280MS   8          /* ~10 s */
#define AUDIO_TIMER_MS   10
#define SBC_STORAGE_SIZE 1030
#define COD_MAJOR_AV     0x04       /* major device class Audio/Video */

typedef struct {
    bd_addr_t addr;
    char      name[32];
    uint8_t   psrm;                 /* page scan repetition mode */
    uint16_t  clock_offset;
    bool      need_name;
} device_t;

static device_t   devs[BT_MAX_DEVICES];
static int        ndev;
static bt_state_t state = BT_OFF;
static bool       enabled, powered, scanning, naming;
static bd_addr_t  cur_addr, pending_addr;
static bool       have_cur, have_pending;

/* A2DP / SBC */
static uint8_t sbc_caps[] = {
    (AVDTP_SBC_44100 << 4) | (AVDTP_SBC_48000 << 4) | AVDTP_SBC_STEREO | AVDTP_SBC_JOINT_STEREO,
    0xFF,                           /* any block length, subbands, allocation */
    2, 53,                          /* bitpool range */
};
static uint8_t  sbc_config[4];
static uint8_t  sdp_a2dp_buf[150];
static avdtp_stream_endpoint_t *endpoint;
static uint8_t  local_seid;
static uint16_t a2dp_cid;
static uint32_t stream_rate, refused_rate;
static bool     stream_open, reconfiguring;

static const btstack_sbc_encoder_t   *sbc;
static btstack_sbc_encoder_bluedroid_t sbc_state;

static struct {
    btstack_timer_source_t timer;
    bool     running;
    uint32_t last_ms, frac, samples_ready;
    int      max_payload;
    uint8_t  storage[SBC_STORAGE_SIZE];
    uint16_t stored;
    bool     ready_to_send;
    uint32_t rtp_ts;
} tx;

/* AVRCP */
static uint8_t  sdp_avrcp_tg_buf[200], sdp_avrcp_ct_buf[200];
static uint16_t avrcp_cid;
static bool     abs_ok;                 /* headset supports absolute volume */
static int      hs_abs = -1;            /* headset volume 0..127, -1 unknown */
static int      want_vol = -1;          /* player volume to send            */
static int      hs_vol_report = -1;     /* headset change for the UI        */
static uint8_t  cmdq[8], cmd_head, cmd_tail;

static struct {                         /* metadata the headset can read */
    avrcp_track_t track;
    char     title[80], artist[64], album[64], genre[1];
    uint32_t tracks;
    uint8_t  status;                    /* avrcp_playback_status_t */
    uint32_t pos_ms, pos_at;
} np;

static btstack_packet_callback_registration_t hci_cb;

#define LOCK()   cyw43_thread_enter()
#define UNLOCK() cyw43_thread_exit()

/* ------------------------------------------------------------------ */
/* Device list                                                         */
/* ------------------------------------------------------------------ */

static device_t *find_dev(const bd_addr_t a)
{
    for (int i = 0; i < ndev; i++)
        if (!bd_addr_cmp(devs[i].addr, a)) return &devs[i];
    return NULL;
}

static device_t *add_dev(const bd_addr_t a)
{
    device_t *d = find_dev(a);
    if (d || ndev >= BT_MAX_DEVICES) return d;
    d = &devs[ndev++];
    memset(d, 0, sizeof *d);
    bd_addr_copy(d->addr, a);
    d->psrm = 1;                    /* R1: sensible default for name requests */
    d->need_name = true;
    return d;
}

/* Ask for the names that the inquiry results did not include, one at a
 * time (the controller handles a single remote name request at once). */
static void request_next_name(void)
{
    if (naming || scanning || state == BT_CONNECTING) return;
    for (int i = 0; i < ndev; i++) {
        if (devs[i].need_name) {
            devs[i].need_name = false;
            naming = gap_remote_name_request(devs[i].addr, devs[i].psrm,
                                             devs[i].clock_offset | 0x8000) == 0;
            if (naming) return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Media                                                               */
/* ------------------------------------------------------------------ */

static void send_media_packet(void)
{
    int frame_len = sbc->sbc_buffer_length(&sbc_state);
    uint8_t frames = (uint8_t)(tx.stored / frame_len);
    tx.storage[0] = frames;         /* SBC media payload header */
    a2dp_source_stream_send_media_payload_rtp(a2dp_cid, local_seid, 0, tx.rtp_ts,
                                              tx.storage, tx.stored + 1);
    tx.rtp_ts += frames * sbc->num_audio_frames(&sbc_state);
    tx.stored = 0;
    tx.ready_to_send = false;
}

static void fill_sbc(void)
{
    unsigned per = sbc->num_audio_frames(&sbc_state);
    uint16_t len = sbc->sbc_buffer_length(&sbc_state);
    while (tx.samples_ready >= per && tx.max_payload - tx.stored >= len) {
        int16_t pcm[256 * 2];
        int got = audio_pull(pcm, (int)per);           /* 0 while paused */
        if (got < (int)per) memset(pcm + 2 * got, 0, (per - (unsigned)got) * 4);
        sbc->encode_signed_16(&sbc_state, pcm, &tx.storage[1 + tx.stored]);
        tx.stored += len;
        tx.samples_ready -= per;
    }
}

static void timer_stop(void)
{
    btstack_run_loop_remove_timer(&tx.timer);
    tx.running = false;
    tx.last_ms = tx.frac = tx.samples_ready = 0;
    tx.stored = 0;
    tx.ready_to_send = false;
}

static void audio_timer(btstack_timer_source_t *t)
{
    /* The player switched sample rate: suspend, renegotiate (in the
     * STREAM_SUSPENDED handler), then restart. */
    if (audio_rate() != stream_rate && audio_rate() != refused_rate && !reconfiguring) {
        timer_stop();
        reconfiguring = true;
        a2dp_source_pause_stream(a2dp_cid, local_seid);
        return;
    }
    btstack_run_loop_set_timer(t, AUDIO_TIMER_MS);
    btstack_run_loop_add_timer(t);

    uint32_t now = btstack_run_loop_get_time_ms();
    uint32_t dt = tx.last_ms ? now - tx.last_ms : AUDIO_TIMER_MS;
    tx.last_ms = now;
    tx.frac += dt * stream_rate;                 /* samples x 1000 */
    tx.samples_ready += tx.frac / 1000;
    tx.frac %= 1000;
    if (tx.samples_ready > stream_rate / 5)      /* link stalled: don't burst */
        tx.samples_ready = stream_rate / 5;

    if (tx.ready_to_send) return;
    fill_sbc();
    if (tx.stored + sbc->sbc_buffer_length(&sbc_state) > tx.max_payload) {
        tx.ready_to_send = true;
        a2dp_source_stream_endpoint_request_can_send_now(a2dp_cid, local_seid);
    }
}

static void timer_start(void)
{
    timer_stop();
    /* storage[0] is the payload header, so SBC frames get SIZE - 1 bytes. */
    tx.max_payload = btstack_min(a2dp_max_media_payload_size(a2dp_cid, local_seid), SBC_STORAGE_SIZE - 1);
    tx.running = true;
    btstack_run_loop_set_timer_handler(&tx.timer, audio_timer);
    btstack_run_loop_set_timer(&tx.timer, AUDIO_TIMER_MS);
    btstack_run_loop_add_timer(&tx.timer);
}

static void set_sink(bool bt)
{
    audio_set_sink_bt(bt);
    board_amp_update();
}

/* ------------------------------------------------------------------ */
/* Connection                                                          */
/* ------------------------------------------------------------------ */

static void start_connect(const bd_addr_t a)
{
    if (scanning) { gap_inquiry_stop(); scanning = false; }
    add_dev(a);
    bd_addr_copy(cur_addr, a);
    have_cur = true;
    state = BT_CONNECTING;
    avdtp_set_preferred_sampling_frequency(endpoint, audio_rate());
    if (a2dp_source_establish_stream(cur_addr, &a2dp_cid) != ERROR_CODE_SUCCESS) {
        state = BT_IDLE;
        have_cur = false;
        a2dp_cid = 0;
    }
}

static void avrcp_gone(void)
{
    avrcp_cid = 0;
    abs_ok = false;
    hs_abs = -1;
}

static void connection_gone(void)
{
    if (avrcp_cid) avrcp_disconnect(avrcp_cid);
    avrcp_gone();
    timer_stop();
    set_sink(false);
    a2dp_cid = 0;
    stream_open = reconfiguring = false;
    have_cur = false;
    if (powered) state = BT_IDLE;
    if (have_pending && powered) {
        have_pending = false;
        start_connect(pending_addr);
    }
    request_next_name();
}

static void configure_sbc(uint8_t *packet)
{
    btstack_sbc_channel_mode_t cm;
    switch (a2dp_subevent_signaling_media_codec_sbc_configuration_get_channel_mode(packet)) {
    case AVDTP_CHANNEL_MODE_JOINT_STEREO: cm = SBC_CHANNEL_MODE_JOINT_STEREO; break;
    case AVDTP_CHANNEL_MODE_STEREO:       cm = SBC_CHANNEL_MODE_STEREO; break;
    case AVDTP_CHANNEL_MODE_DUAL_CHANNEL: cm = SBC_CHANNEL_MODE_DUAL_CHANNEL; break;
    default:                              cm = SBC_CHANNEL_MODE_MONO; break;
    }
    stream_rate = a2dp_subevent_signaling_media_codec_sbc_configuration_get_sampling_frequency(packet);
    sbc = btstack_sbc_encoder_bluedroid_init_instance(&sbc_state);
    sbc->configure(&sbc_state, SBC_MODE_STANDARD,
                   a2dp_subevent_signaling_media_codec_sbc_configuration_get_block_length(packet),
                   a2dp_subevent_signaling_media_codec_sbc_configuration_get_subbands(packet),
                   (btstack_sbc_allocation_method_t)(a2dp_subevent_signaling_media_codec_sbc_configuration_get_allocation_method(packet) - 1),
                   (uint16_t)stream_rate,
                   a2dp_subevent_signaling_media_codec_sbc_configuration_get_max_bitpool_value(packet),
                   cm);
}

static void a2dp_handler(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    (void)channel; (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_A2DP_META) return;
    switch (hci_event_a2dp_meta_get_subevent_code(packet)) {
    case A2DP_SUBEVENT_SIGNALING_CONNECTION_ESTABLISHED:
        if (a2dp_subevent_signaling_connection_established_get_status(packet) != ERROR_CODE_SUCCESS) {
            printf("bt: connection failed\n");
            connection_gone();
            break;
        }
        a2dp_cid = a2dp_subevent_signaling_connection_established_get_a2dp_cid(packet);
        /* Most headsets open AVRCP themselves; this covers the rest. If
         * theirs arrives first, BTstack refuses ours and keeps theirs. */
        if (!avrcp_cid && avrcp_connect(cur_addr, &avrcp_cid) != ERROR_CODE_SUCCESS)
            avrcp_cid = 0;
        break;
    case A2DP_SUBEVENT_SIGNALING_MEDIA_CODEC_SBC_CONFIGURATION:
        configure_sbc(packet);
        break;
    case A2DP_SUBEVENT_STREAM_ESTABLISHED:
        if (a2dp_subevent_stream_established_get_status(packet) != ERROR_CODE_SUCCESS) {
            a2dp_source_disconnect(a2dp_cid);
            break;
        }
        stream_open = true;
        refused_rate = 0;
        if (stream_rate != audio_rate()) {
            reconfiguring = true;
            a2dp_source_reconfigure_stream_sampling_frequency(a2dp_cid, audio_rate());
        } else {
            a2dp_source_start_stream(a2dp_cid, local_seid);
        }
        break;
    case A2DP_SUBEVENT_STREAM_RECONFIGURED:
        /* On failure the stream keeps its old rate and plays off-pitch;
         * sinks must support both 44.1 and 48 kHz, so this is rare. */
        if (a2dp_subevent_stream_reconfigured_get_status(packet) != ERROR_CODE_SUCCESS) {
            refused_rate = audio_rate();       /* don't retry for this rate */
            printf("bt: rate change to %lu Hz refused\n", (unsigned long)refused_rate);
        }
        a2dp_source_start_stream(a2dp_cid, local_seid);
        break;
    case A2DP_SUBEVENT_STREAM_STARTED:
        reconfiguring = false;
        state = BT_CONNECTED;
        set_sink(true);
        timer_start();
        request_next_name();                   /* e.g. reconnected at boot */
        printf("bt: streaming at %lu Hz\n", (unsigned long)stream_rate);
        break;
    case A2DP_SUBEVENT_STREAMING_CAN_SEND_MEDIA_PACKET_NOW:
        send_media_packet();
        break;
    case A2DP_SUBEVENT_STREAM_SUSPENDED:
        timer_stop();
        if (reconfiguring)                     /* rate change in progress */
            a2dp_source_reconfigure_stream_sampling_frequency(a2dp_cid, audio_rate());
        else                                   /* suspended by the headset */
            a2dp_source_start_stream(a2dp_cid, local_seid);
        break;
    case A2DP_SUBEVENT_STREAM_RELEASED:
        timer_stop();
        stream_open = false;
        break;
    case A2DP_SUBEVENT_SIGNALING_CONNECTION_RELEASED:
        printf("bt: disconnected\n");
        connection_gone();
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* AVRCP                                                               */
/* ------------------------------------------------------------------ */

/* Player volume 0..VOLUME_STEPS <-> AVRCP absolute volume 0..127. The pair
 * round-trips exactly, so a value never bounces between the two. */
static int to_abs(int v)   { return v * 127 / VOLUME_STEPS; }
static int from_abs(int a) { return (a * VOLUME_STEPS + 63) / 127; }

static void push_volume(void)
{
    if (!avrcp_cid || !abs_ok || want_vol < 0) return;
    if (hs_abs >= 0 && from_abs(hs_abs) == want_vol) return;
    if (avrcp_controller_set_absolute_volume(avrcp_cid, (uint8_t)to_abs(want_vol)) == ERROR_CODE_SUCCESS)
        hs_abs = to_abs(want_vol);
}

static void push_now_playing(void)
{
    if (!avrcp_cid) return;
    avrcp_target_set_now_playing_info(avrcp_cid, &np.track, (uint16_t)btstack_min(np.tracks, 0xFFFF));
    avrcp_target_set_playback_status(avrcp_cid, (avrcp_playback_status_t)np.status);
}

static void queue_cmd(bt_cmd_t c)
{
    uint8_t next = (uint8_t)((cmd_head + 1) % sizeof cmdq);
    if (next == cmd_tail) return;                  /* full: drop */
    cmdq[cmd_head] = (uint8_t)c;
    cmd_head = next;
}

static void avrcp_handler(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    (void)channel; (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
    bd_addr_t a;
    switch (hci_event_avrcp_meta_get_subevent_code(packet)) {
    case AVRCP_SUBEVENT_CONNECTION_ESTABLISHED: {
        uint16_t cid = avrcp_subevent_connection_established_get_avrcp_cid(packet);
        if (avrcp_subevent_connection_established_get_status(packet) != ERROR_CODE_SUCCESS) {
            if (cid == avrcp_cid) avrcp_gone();
            break;
        }
        avrcp_subevent_connection_established_get_bd_addr(packet, a);
        if (!have_cur || bd_addr_cmp(a, cur_addr)) {   /* not our headset */
            avrcp_disconnect(cid);
            break;
        }
        avrcp_cid = cid;
        avrcp_target_support_event(cid, AVRCP_NOTIFICATION_EVENT_PLAYBACK_STATUS_CHANGED);
        avrcp_target_support_event(cid, AVRCP_NOTIFICATION_EVENT_TRACK_CHANGED);
        push_now_playing();
        /* Accepted only by headsets with absolute volume; the reply (and
         * the headset's current volume) arrives in avrcp_ct_handler. */
        avrcp_controller_enable_notification(cid, AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED);
        printf("bt: AVRCP connected\n");
        break;
    }
    case AVRCP_SUBEVENT_CONNECTION_RELEASED:
        if (avrcp_subevent_connection_released_get_avrcp_cid(packet) == avrcp_cid) avrcp_gone();
        break;
    default:
        break;
    }
}

/* Target role: commands from the headset. */
static void avrcp_tg_handler(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    (void)channel; (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
    switch (hci_event_avrcp_meta_get_subevent_code(packet)) {
    case AVRCP_SUBEVENT_PLAY_STATUS_QUERY: {
        uint32_t pos = np.pos_ms;
        if (np.status == AVRCP_PLAYBACK_STATUS_PLAYING) pos += btstack_run_loop_get_time_ms() - np.pos_at;
        if (np.track.song_length_ms && pos > np.track.song_length_ms) pos = np.track.song_length_ms;
        avrcp_target_play_status(avrcp_cid, np.track.song_length_ms, pos, (avrcp_playback_status_t)np.status);
        break;
    }
    case AVRCP_SUBEVENT_OPERATION: {
        if (!avrcp_subevent_operation_get_button_pressed(packet)) break;   /* ignore releases */
        bt_cmd_t c = BT_CMD_NONE;
        switch (avrcp_subevent_operation_get_operation_id(packet)) {
        case AVRCP_OPERATION_ID_PLAY:         c = BT_CMD_PLAY; break;
        case AVRCP_OPERATION_ID_PAUSE:        c = BT_CMD_PAUSE; break;
        case AVRCP_OPERATION_ID_STOP:         c = BT_CMD_STOP; break;
        case AVRCP_OPERATION_ID_FORWARD:      c = BT_CMD_NEXT; break;
        case AVRCP_OPERATION_ID_BACKWARD:     c = BT_CMD_PREV; break;
        case AVRCP_OPERATION_ID_FAST_FORWARD: c = BT_CMD_FFWD; break;
        case AVRCP_OPERATION_ID_REWIND:       c = BT_CMD_REWIND; break;
        case AVRCP_OPERATION_ID_VOLUME_UP:    c = BT_CMD_VOL_UP; break;
        case AVRCP_OPERATION_ID_VOLUME_DOWN:  c = BT_CMD_VOL_DOWN; break;
        default: break;
        }
        if (c != BT_CMD_NONE) queue_cmd(c);
        break;
    }
    default:
        break;
    }
}

/* Controller role: the headset's absolute volume. */
static void avrcp_ct_handler(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    (void)channel; (void)size;
    if (type != HCI_EVENT_PACKET || hci_event_packet_get_type(packet) != HCI_EVENT_AVRCP_META) return;
    switch (hci_event_avrcp_meta_get_subevent_code(packet)) {
    case AVRCP_SUBEVENT_NOTIFICATION_STATE:
        if (avrcp_subevent_notification_state_get_event_id(packet) == AVRCP_NOTIFICATION_EVENT_VOLUME_CHANGED &&
            avrcp_subevent_notification_state_get_status(packet) == ERROR_CODE_SUCCESS &&
            avrcp_subevent_notification_state_get_enabled(packet)) {
            abs_ok = true;
            printf("bt: headset has absolute volume\n");
        }
        break;
    case AVRCP_SUBEVENT_NOTIFICATION_VOLUME_CHANGED: {
        /* The first report (interim) is the headset's current volume; later
         * ones are changes made on the headset. Either way the player
         * adopts it, so the headset keeps the level it was left at. */
        int abs_v = avrcp_subevent_notification_volume_changed_get_absolute_volume(packet);
        if (abs_v == hs_abs) break;                    /* echo of ours */
        hs_abs = abs_v;
        want_vol = hs_vol_report = from_abs(abs_v);
        break;
    }
    default:
        break;
    }
}

static void hci_handler(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    (void)channel; (void)size;
    if (type != HCI_EVENT_PACKET) return;
    bd_addr_t a;
    device_t *d;
    switch (hci_event_packet_get_type(packet)) {
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
            powered = true;
            state = BT_IDLE;
            if (have_pending) {
                have_pending = false;
                start_connect(pending_addr);
            }
        } else if (btstack_event_state_get_state(packet) == HCI_STATE_OFF) {
            powered = false;
            state = BT_OFF;
        }
        break;
    case HCI_EVENT_PIN_CODE_REQUEST:           /* legacy pairing */
        hci_event_pin_code_request_get_bd_addr(packet, a);
        gap_pin_code_response(a, "0000");
        break;
    case GAP_EVENT_INQUIRY_RESULT: {
        uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);
        if (((cod >> 8) & 0x1F) != COD_MAJOR_AV) break;     /* audio devices only */
        gap_event_inquiry_result_get_bd_addr(packet, a);
        if (!(d = add_dev(a))) break;
        d->psrm = gap_event_inquiry_result_get_page_scan_repetition_mode(packet);
        d->clock_offset = gap_event_inquiry_result_get_clock_offset(packet);
        if (gap_event_inquiry_result_get_name_available(packet)) {
            int n = gap_event_inquiry_result_get_name_len(packet);
            if (n > (int)sizeof d->name - 1) n = sizeof d->name - 1;
            memcpy(d->name, gap_event_inquiry_result_get_name(packet), (size_t)n);
            d->name[n] = 0;
            d->need_name = false;
        }
        break;
    }
    case GAP_EVENT_INQUIRY_COMPLETE:
        scanning = false;
        request_next_name();
        break;
    case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE:
        naming = false;
        hci_event_remote_name_request_complete_get_bd_addr(packet, a);
        if ((d = find_dev(a)) && !hci_event_remote_name_request_complete_get_status(packet))
            snprintf(d->name, sizeof d->name, "%s",
                     hci_event_remote_name_request_complete_get_remote_name(packet));
        request_next_name();
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Public (UI context)                                                 */
/* ------------------------------------------------------------------ */

static bool radio_ok;
bool bt_radio_ok(void) { return radio_ok; }

void bt_init(void)
{
    if (cyw43_arch_init()) {                    /* also starts BTstack */
        printf("bt: CYW43 init failed\n");
        return;
    }
    radio_ok = true;
    LOCK();
    l2cap_init();
    sdp_init();
    a2dp_source_init();
    a2dp_source_register_packet_handler(a2dp_handler);
    endpoint = a2dp_source_create_stream_endpoint(AVDTP_AUDIO, AVDTP_CODEC_SBC, sbc_caps, sizeof sbc_caps,
                                                  sbc_config, sizeof sbc_config);
    local_seid = avdtp_local_seid(endpoint);
    a2dp_source_create_sdp_record(sdp_a2dp_buf, sdp_create_service_record_handle(),
                                  AVDTP_SOURCE_FEATURE_MASK_PLAYER, NULL, NULL);
    sdp_register_service(sdp_a2dp_buf);

    avrcp_init();
    avrcp_register_packet_handler(avrcp_handler);
    avrcp_target_init();
    avrcp_target_register_packet_handler(avrcp_tg_handler);
    avrcp_controller_init();
    avrcp_controller_register_packet_handler(avrcp_ct_handler);
    /* Target: Category 1 (player), takes play/pause etc. Controller:
     * Category 2 (monitor/amplifier), needed to set absolute volume. */
    avrcp_target_create_sdp_record(sdp_avrcp_tg_buf, sdp_create_service_record_handle(),
                                   AVRCP_FEATURE_MASK_CATEGORY_PLAYER_OR_RECORDER, NULL, NULL);
    sdp_register_service(sdp_avrcp_tg_buf);
    avrcp_controller_create_sdp_record(sdp_avrcp_ct_buf, sdp_create_service_record_handle(),
                                       AVRCP_FEATURE_MASK_CATEGORY_MONITOR_OR_AMPLIFIER, NULL, NULL);
    sdp_register_service(sdp_avrcp_ct_buf);
    np.track.title = np.title;
    np.track.artist = np.artist;
    np.track.album = np.album;
    np.track.genre = np.genre;

    gap_set_local_name(FW_NAME);
    gap_set_class_of_device(0x20041C);         /* Audio service, A/V: portable audio */
    gap_discoverable_control(0);
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_ssp_set_auto_accept(1);
    hci_set_inquiry_mode(INQUIRY_MODE_RSSI_AND_EIR);
    hci_set_master_slave_policy(0);
    hci_cb.callback = hci_handler;
    hci_add_event_handler(&hci_cb);
    UNLOCK();
}

bool bt_available(void) { return endpoint != NULL; }

void bt_enable(bool on)
{
    LOCK();
    if (on != enabled) {
        enabled = on;
        if (!on) {
            have_pending = false;
            if (scanning) gap_inquiry_stop();
            scanning = naming = false;
            if (a2dp_cid) a2dp_source_disconnect(a2dp_cid);
            if (avrcp_cid) avrcp_disconnect(avrcp_cid);
            avrcp_gone();
            timer_stop();
            set_sink(false);
            a2dp_cid = 0;
            have_cur = false;
            state = BT_OFF;
        }
        hci_power_control(on ? HCI_POWER_ON : HCI_POWER_OFF);
    }
    UNLOCK();
}

bt_state_t bt_state(void)  { return state; }
bool       bt_scanning(void) { return scanning; }

void bt_scan(void)
{
    LOCK();
    if (powered && !scanning && state != BT_CONNECTING) {
        /* Keep the connected headset; forget the rest. */
        int keep = 0;
        for (int i = 0; i < ndev; i++)
            if (have_cur && !bd_addr_cmp(devs[i].addr, cur_addr)) devs[keep++] = devs[i];
        ndev = keep;
        scanning = gap_inquiry_start(INQUIRY_1280MS) == 0;
    }
    UNLOCK();
}

int bt_device_count(void) { return ndev; }

bool bt_device(int i, char *name, int name_len, uint8_t addr[6])
{
    bool ok = false;
    LOCK();
    if (i >= 0 && i < ndev) {
        snprintf(name, (size_t)name_len, "%s", devs[i].name);
        memcpy(addr, devs[i].addr, 6);
        ok = true;
    }
    UNLOCK();
    return ok;
}

void bt_connect(const uint8_t addr[6])
{
    LOCK();
    if (enabled) {
        if (!powered || a2dp_cid) {             /* after power-up / disconnect */
            bd_addr_copy(pending_addr, (uint8_t *)addr);
            have_pending = true;
            if (a2dp_cid) a2dp_source_disconnect(a2dp_cid);
        } else if (state == BT_IDLE) {
            start_connect((uint8_t *)addr);
        }
    }
    UNLOCK();
}

void bt_disconnect(void)
{
    LOCK();
    have_pending = false;
    if (a2dp_cid) a2dp_source_disconnect(a2dp_cid);
    UNLOCK();
}

bool bt_connected_addr(uint8_t addr[6])
{
    LOCK();
    bool ok = have_cur;
    if (ok) memcpy(addr, cur_addr, 6);
    UNLOCK();
    return ok;
}

bt_cmd_t bt_command(void)
{
    bt_cmd_t c = BT_CMD_NONE;
    LOCK();
    if (cmd_tail != cmd_head) {
        c = (bt_cmd_t)cmdq[cmd_tail];
        cmd_tail = (uint8_t)((cmd_tail + 1) % sizeof cmdq);
    }
    UNLOCK();
    return c;
}

bool bt_abs_volume(void) { return abs_ok; }

void bt_set_volume(int v)
{
    LOCK();
    want_vol = v;
    push_volume();
    UNLOCK();
}

int bt_headset_volume(void)
{
    LOCK();
    int v = hs_vol_report;
    hs_vol_report = -1;
    UNLOCK();
    return v;
}

void bt_now_playing(uint32_t track_seq, const char *title, const char *artist,
                    const char *album, uint32_t track_no, uint32_t tracks, uint32_t len_ms)
{
    LOCK();
    snprintf(np.title, sizeof np.title, "%s", title);
    snprintf(np.artist, sizeof np.artist, "%s", artist);
    snprintf(np.album, sizeof np.album, "%s", album);
    memset(np.track.track_id, track_no ? 0 : 0xFF, 8);    /* FF..FF: none */
    if (track_no) big_endian_store_32(np.track.track_id, 4, track_seq);
    np.track.track_nr = (uint16_t)btstack_min(track_no, 0xFFFF);
    np.track.song_length_ms = len_ms;
    np.tracks = tracks;
    push_now_playing();
    UNLOCK();
}

void bt_play_status(int pstate, uint32_t pos_ms)
{
    static const uint8_t map[] = { AVRCP_PLAYBACK_STATUS_STOPPED, AVRCP_PLAYBACK_STATUS_PLAYING,
                                   AVRCP_PLAYBACK_STATUS_PAUSED };
    LOCK();
    np.status = pstate >= 0 && pstate < 3 ? map[pstate] : AVRCP_PLAYBACK_STATUS_STOPPED;
    np.pos_ms = pos_ms;
    np.pos_at = btstack_run_loop_get_time_ms();
    if (avrcp_cid) avrcp_target_set_playback_status(avrcp_cid, (avrcp_playback_status_t)np.status);
    UNLOCK();
}
