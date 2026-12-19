#include "config.h"
#include "dl.h"
#include "ipc.h"
#include "kbit.h"
#include "kdown.h"
#include "rules.h"
#include "ui.h"
#include "ytdlp.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

/* Deterministic splitmix64 PRNG */
static uint64_t g_rng = 0x9e3779b97f4a7c15ULL;

static uint64_t rng_next(void) {
    uint64_t z = (g_rng += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static uint32_t rng_u32(uint32_t bound) {
    return bound ? (uint32_t)(rng_next() % bound) : 0;
}

static void fill_rand_bytes(char *buf, size_t len) {
    static const char alphabet[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
        " \t\r\n\"'\\/:;[]{}(),.=+-_%#!~?";
    for (size_t i = 0; i < len; i++) {
        if (rng_u32(16) == 0) {
            buf[i] = (char)(rng_u32(255) + 1);
        } else {
            buf[i] = alphabet[rng_u32((uint32_t)(sizeof(alphabet) - 1))];
        }
    }
    buf[len] = '\0';
}

/* 1. Shadow-model verification of download list & selection invariants */
static void prop_state_downloads_model(void) {
    kdown_state_t st;
    kdown_state_init(&st);

    uint32_t model_ids[KDOWN_MAX_DOWNLOADS];
    size_t model_count = 0;
    size_t model_sel = 0;
    uint32_t next_id = 1;

    for (int step = 0; step < 2000; step++) {
        uint32_t op = rng_u32(3);
        if (op == 0 || (op == 1 && model_count == 0)) {
            char url[64];
            snprintf(url, sizeof(url), "https://example.com/v/%d", step);
            kdown_dl_t *dl = (step & 1)
                ? kdown_state_add_file_download(&st, url, "file.pdf", "/tmp", "Documents")
                : kdown_state_add_download(&st, url, "T", "/tmp",
                                           (kdown_quality_t)rng_u32(QUAL_COUNT));
            if (model_count < KDOWN_MAX_DOWNLOADS) {
                assert(dl != NULL);
                assert(dl->id == next_id);
                model_ids[model_count++] = next_id++;
            } else {
                assert(dl == NULL);
            }
        } else if (op == 1) {
            size_t idx = rng_u32((uint32_t)model_count);
            kdown_state_remove_download(&st, idx);
            if (idx + 1 < model_count) {
                memmove(&model_ids[idx], &model_ids[idx + 1],
                        (model_count - idx - 1) * sizeof(uint32_t));
            }
            model_count--;
            if (model_count == 0) {
                model_sel = 0;
            } else if (idx < model_sel) {
                model_sel--;
            } else if (model_sel >= model_count) {
                model_sel = model_count - 1;
            }
        } else {
            if (model_count > 0) {
                size_t ns = rng_u32((uint32_t)model_count);
                st.dl_sel = ns;
                model_sel = ns;
            }
        }

        assert(st.dl_count == model_count);
        assert(st.dl_sel == model_sel);
        if (st.dl_count > 0) assert(st.dl_sel < st.dl_count);
        for (size_t i = 0; i < model_count; i++) {
            assert(st.dls[i].id == model_ids[i]);
        }
    }

    kdown_state_free(&st);
}

/* 2. Candidate deduplication & selection count invariants */
static void prop_candidates_unique(void) {
    kdown_state_t st;
    kdown_state_init(&st);

    for (int i = 0; i < 600; i++) {
        kdown_candidate_t c = {0};
        uint32_t id = rng_u32(40);
        snprintf(c.url, sizeof(c.url), "https://example.com/video/%u", id);
        snprintf(c.title, sizeof(c.title), "Title %u", id);
        c.source = (kdown_cand_source_t)rng_u32(4);
        c.selected = (rng_u32(2) == 1);
        kdown_state_add_candidate(&st, &c);

        size_t sel_check = 0;
        for (size_t a = 0; a < st.cand_count; a++) {
            if (st.cands[a].selected) sel_check++;
            for (size_t b = a + 1; b < st.cand_count; b++) {
                assert(strcmp(st.cands[a].url, st.cands[b].url) != 0);
            }
        }
        assert(sel_check == kdown_state_selected_cand_count(&st));
    }

    kdown_state_free(&st);
}

/* 3. Config TOML fuzzing (all sections) */
static void prop_fuzz_config(void) {
    char buf[512];
    for (int i = 0; i < 2000; i++) {
        size_t len = rng_u32(sizeof(buf) - 1);
        fill_rand_bytes(buf, len);
        kdown_config_t cfg;
        config_default(&cfg);
        assert(config_parse_buf(buf, len, &cfg));
        assert(cfg.max_concurrent >= 1 && cfg.max_concurrent <= 8);
        assert(cfg.default_quality < QUAL_COUNT);
        assert(cfg.settings.privacy.mode < PRIV_COUNT);
        assert(cfg.settings.ext_rule_count <= KDOWN_MAX_EXT_RULES);
        assert(memchr(cfg.download_dir, '\0', sizeof(cfg.download_dir)) != NULL);
    }
}

/* 4. Native messaging JSON fuzzing & ADD2 round-trip */
static void prop_fuzz_ipc_json(void) {
    char buf[512];
    ipc_native_msg_t msg;

    for (int i = 0; i < 2500; i++) {
        size_t len = rng_u32(sizeof(buf) - 1);
        fill_rand_bytes(buf, len);
        if (ipc_parse_native_json(buf, len, &msg)) {
            assert(ytdlp_is_valid_url(msg.url));
            assert(msg.media_count <= KDOWN_MAX_EXTRA_MEDIA);
        }
    }

    for (int i = 0; i < 500; i++) {
        uint32_t mcnt = rng_u32(6);
        const char *kind = (i & 1) ? "file" : "media";
        char json[4096];
        int pos = snprintf(json, sizeof(json),
                           "{\"url\":\"https://example.com/p/%d\","
                           "\"title\":\"Item #%d \\\"ok\\\"\","
                           "\"filename\":\"item_%d.pdf\","
                           "\"kind\":\"%s\",\"media\":[",
                           i, i, i, kind);
        for (uint32_t m = 0; m < mcnt; m++) {
            pos += snprintf(json + pos, sizeof(json) - (size_t)pos,
                            "%s\"https://cdn.example.com/m/%d/%u.mp4\"",
                            m ? "," : "", i, m);
        }
        pos += snprintf(json + pos, sizeof(json) - (size_t)pos, "]}");

        assert(ipc_parse_native_json(json, (size_t)pos, &msg));
        assert(msg.media_count == mcnt);
        assert(strcmp(msg.kind, kind) == 0);

        char wire[IPC_CLIENT_BUF_SIZE];
        size_t wlen = 0;
        assert(ipc_format_add_cmd(&msg, wire, sizeof(wire), &wlen));

        bool is_raise = false;
        ipc_native_msg_t dec;
        assert(ipc_parse_line(wire, &is_raise, &dec));
        assert(!is_raise);
        assert(strcmp(dec.url, msg.url) == 0);
        assert(strcmp(dec.kind, kind) == 0);
        assert(strcmp(dec.filename, msg.filename) == 0);
        assert(dec.media_count == mcnt);
    }
}

/* 5. yt-dlp probe & progress parser fuzzing */
static void prop_fuzz_ytdlp(void) {
    char buf[512];
    kdown_candidate_t cand;
    kdown_dl_t dl;

    for (int i = 0; i < 2500; i++) {
        size_t len = rng_u32(sizeof(buf) - 1);
        fill_rand_bytes(buf, len);

        if (rng_u32(3) == 0 && len + 12 < sizeof(buf)) {
            memmove(buf + 11, buf, len + 1);
            memcpy(buf, "KDOWN_ITEM\t", 11);
        }
        if (ytdlp_parse_probe_line(buf, "https://example.com/f", &cand)) {
            assert(ytdlp_is_valid_url(cand.url));
            assert(cand.title[0] != '\0');
            assert(cand.max_height >= 0 && cand.max_height <= 16384);
            assert(cand.fps >= 0 && cand.fps <= 1000);
            assert(strcmp(cand.ext, "ext") != 0);
            kdown_dl_opts_t opts;
            kdown_dl_opts_default(&opts);
            opts.video_fmt = (kdown_video_fmt_t)rng_u32(VID_FMT_COUNT);
            opts.audio_fmt = (kdown_audio_fmt_t)rng_u32(AUD_FMT_COUNT);
            opts.sub_mode = (kdown_sub_mode_t)rng_u32(SUB_COUNT);
            opts.embed_metadata = (rng_u32(2) == 1);
            opts.embed_thumbnail = (rng_u32(2) == 1);
            char suf[KDOWN_MAX_EXT + 2];
            ytdlp_candidate_rename_suffix_ex(&cand, (kdown_quality_t)rng_u32(QUAL_COUNT),
                                             &opts, suf, sizeof(suf));
            if (suf[0] != '\0') {
                assert(suf[0] == '.');
                assert(strcmp(suf, ".ext") != 0);
                assert(strchr(suf, '%') == NULL);
                assert(strchr(suf, '/') == NULL);
            }
            char detail[256];
            ytdlp_format_candidate_detail(&cand, detail, sizeof(detail));
            assert(memchr(detail, '\0', sizeof(detail)) != NULL);
        }

        memset(&dl, 0, sizeof(dl));
        if (rng_u32(3) == 0 && len + 12 < sizeof(buf)) {
            memmove(buf + 11, buf, len + 1);
            memcpy(buf, "KDOWN_PROG\t", 11);
        }
        ytdlp_parse_progress_line(buf, &dl);
        assert(isfinite(dl.percent));
        assert(dl.percent >= 0.0f && dl.percent <= 100.0f);

        /* Fuzz subtitle JSON scanner & effective-opts invariants */
        kdown_candidate_t sc;
        memset(&sc, 0, sizeof(sc));
        sc.kind = DL_KIND_MEDIA;
        char sbuf[300];
        if (rng_u32(2) == 0) {
            snprintf(sbuf, sizeof(sbuf), "KDOWN_SUBS\t%s", buf);
        } else {
            snprintf(sbuf, sizeof(sbuf), "KDOWN_AUTOSUBS\t%s", buf);
        }
        if (ytdlp_parse_subs_line(sbuf, &sc)) {
            assert(sc.sub_known);
            assert(sc.manual_lang_count <= KDOWN_MAX_SUB_LANGS);
            assert(sc.auto_lang_count <= KDOWN_MAX_SUB_LANGS);
            for (size_t k = 0; k < sc.manual_lang_count; k++) {
                assert(sc.manual_langs[k][0] != '\0');
                assert(sc.manual_langs[k][0] != '-');
                assert(strncasecmp(sc.manual_langs[k], "live_chat", 9) != 0);
                assert(strcasecmp(sc.manual_langs[k], "danmaku") != 0);
            }
            for (size_t k = 0; k < sc.auto_lang_count; k++) {
                assert(sc.auto_langs[k][0] != '\0');
                assert(sc.auto_langs[k][0] != '-');
                assert(strncasecmp(sc.auto_langs[k], "live_chat", 9) != 0);
                assert(strcasecmp(sc.auto_langs[k], "danmaku") != 0);
            }
        }
        kdown_state_t pst;
        kdown_state_init(&pst);
        snprintf(sc.url, sizeof(sc.url), "https://example.com/v");
        sc.selected = true;
        sc.thumb_known = (rng_u32(2) == 1);
        sc.has_thumbnail = (rng_u32(2) == 1);
        if (rng_u32(3) == 0) snprintf(sc.ext, sizeof(sc.ext), "webm");
        pst.picker_kind = DL_KIND_MEDIA;
        kdown_state_add_candidate(&pst, &sc);
        kdown_quality_t pq = (kdown_quality_t)rng_u32(QUAL_COUNT);
        bool pff = (rng_u32(2) == 1);
        kdown_dl_opts_t popts;
        kdown_dl_opts_default(&popts);
        popts.video_fmt = (kdown_video_fmt_t)rng_u32(VID_FMT_COUNT);
        popts.audio_fmt = (kdown_audio_fmt_t)rng_u32(AUD_FMT_COUNT);
        popts.sub_mode = (kdown_sub_mode_t)rng_u32(SUB_COUNT);
        popts.embed_metadata = (rng_u32(2) == 1);
        popts.embed_thumbnail = (rng_u32(2) == 1);
        kdown_picker_info_t pinfo;
        kdown_effective_opts_t peff;
        ytdlp_compute_picker_info(&pst, pq, popts.video_fmt, pff, &pinfo);
        ytdlp_resolve_effective_opts(pq, &popts, &pinfo, pff, &peff);
        if (pq == QUAL_AUDIO) assert(peff.sub_mode == SUB_OFF);
        if (pinfo.sub_known && !pinfo.any_subs) assert(peff.sub_mode == SUB_OFF);
        if (!pff) {
            assert(!peff.embed_metadata);
            assert(!peff.embed_thumbnail);
            assert(peff.audio_fmt == AUD_FMT_ORIG);
            assert(peff.video_fmt == VID_FMT_AUTO);
            assert(peff.sub_mode != SUB_EMBED);
        }
        if (peff.is_webm) assert(!peff.embed_thumbnail);
        if (pinfo.thumb_known && !pinfo.any_thumbnail) assert(!peff.embed_thumbnail);
        kdown_state_free(&pst);
    }
}

/* 6. Rules, filename sanitization & routing fuzzing */
static void prop_fuzz_rules(void) {
    char buf[256];
    char fname[KDOWN_MAX_TITLE];
    char ext[KDOWN_MAX_EXT];
    char dir[KDOWN_MAX_PATH];
    char lbl[KDOWN_MAX_RULE_LABEL];

    kdown_settings_t s;
    rules_default_settings(&s, "/home/fuzz");
    rules_set_ext_rule(&s, "pdf", "/home/fuzz/PDF");
    rules_set_ext_rule(&s, "tar.gz", "/home/fuzz/Tar");

    for (int i = 0; i < 2500; i++) {
        size_t len = rng_u32(sizeof(buf) - 1);
        fill_rand_bytes(buf, len);

        rules_sanitize_filename(buf, fname, sizeof(fname));
        assert(fname[0] != '\0');
        assert(strchr(fname, '/') == NULL);
        assert(strchr(fname, '\\') == NULL);
        assert(strstr(fname, "..") == NULL);
        assert(fname[0] != '.');
        for (size_t k = 0; fname[k]; k++) {
            unsigned char c = (unsigned char)fname[k];
            assert(c >= 0x20 && c != 0x7f);
        }

        rules_filename_from_url(buf, fname, sizeof(fname));
        assert(fname[0] != '\0');
        assert(strchr(fname, '/') == NULL);
        assert(strstr(fname, "..") == NULL);

        if (rules_normalize_ext(buf, ext, sizeof(ext))) {
            assert(ext[0] != '\0' && ext[0] != '.');
            assert(strstr(ext, "..") == NULL);
            assert(strchr(ext, '/') == NULL);
        }

        rules_resolve_dir(&s, (i & 1) ? DL_KIND_FILE : DL_KIND_MEDIA,
                          (kdown_quality_t)rng_u32(QUAL_COUNT),
                          fname, buf, dir, sizeof(dir), lbl, sizeof(lbl));
        assert(dir[0] != '\0');
        assert(lbl[0] != '\0');
    }
}

/* 7. curl progress & proxy URL parser fuzzing */
static void prop_fuzz_curl_and_privacy(void) {
    char buf[256];
    kdown_dl_t dl;
    char host[128];
    uint16_t port = 0;

    for (int i = 0; i < 2500; i++) {
        size_t len = rng_u32(sizeof(buf) - 1);
        fill_rand_bytes(buf, len);

        memset(&dl, 0, sizeof(dl));
        dl_parse_curl_line(buf, &dl);
        assert(isfinite(dl.percent));
        assert(dl.percent >= 0.0f && dl.percent <= 100.0f);

        if (dl_parse_proxy_host_port(buf, host, sizeof(host), &port)) {
            assert(host[0] != '\0');
            assert(port >= 1);
        }
    }
}

/* 8. Picker URI decoder fuzzing */
static void prop_fuzz_picker_uri(void) {
    char buf[256];
    char out[KDOWN_MAX_PATH];
    for (int i = 0; i < 2000; i++) {
        size_t len = rng_u32(sizeof(buf) - 1);
        fill_rand_bytes(buf, len);
        if (rng_u32(2) == 0 && len + 8 < sizeof(buf)) {
            memmove(buf + 8, buf, len + 1);
            memcpy(buf, "file:///", 8);
        }
        if (kbit_picker_decode_uri(buf, out, sizeof(out))) {
            assert(out[0] != '\0');
            assert(strcmp(out, "-") != 0);
        }
    }
}

/* 9. Randomized AF_UNIX multi-chunk split-write IPC server test */
typedef struct {
    int count;
    int valid_adds;
} sock_prop_ctx_t;

static void sock_prop_cb(const char *line, void *user) {
    sock_prop_ctx_t *ctx = (sock_prop_ctx_t *)user;
    ctx->count++;
    bool is_raise = false;
    ipc_native_msg_t m;
    if (ipc_parse_line(line, &is_raise, &m) && !is_raise) {
        ctx->valid_adds++;
    }
}

static void prop_ipc_split_writes(void) {
    char dir[] = "/tmp/kdown-prop-XXXXXX";
    assert(mkdtemp(dir) != NULL);
    char spath[96];
    snprintf(spath, sizeof(spath), "%s/kdown.sock", dir);

    ipc_server_t srv;
    assert(ipc_server_init(&srv, spath));

    int expected = 0;
    sock_prop_ctx_t ctx = {0};

    for (int conn = 0; conn < 20; conn++) {
        int cfd = socket(AF_UNIX, SOCK_STREAM, 0);
        assert(cfd >= 0);
        struct sockaddr_un sa = {0};
        sa.sun_family = AF_UNIX;
        snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", spath);
        assert(connect(cfd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
        ipc_server_accept(&srv);

        int slot = -1;
        for (int s = 0; s < IPC_MAX_CLIENTS; s++) {
            if (srv.clients[s].fd >= 0) { slot = s; break; }
        }
        assert(slot >= 0);

        char payload[512];
        int plen = snprintf(payload, sizeof(payload),
                            "ADD2\tfile\thttps://example.com/c/%d.pdf\t%d.pdf\tDoc %d\n"
                            "ADD\thttps://example.com/d/%d\tSecond %d\n",
                            conn, conn, conn, conn, conn);
        expected += 2;

        size_t off = 0;
        while (off < (size_t)plen) {
            size_t chunk = 1 + rng_u32(17);
            if (off + chunk > (size_t)plen) chunk = (size_t)plen - off;
            assert(write(cfd, payload + off, chunk) == (ssize_t)chunk);
            off += chunk;
            ipc_server_read_client(&srv, slot, sock_prop_cb, &ctx);
        }
        close(cfd);
        ipc_server_read_client(&srv, slot, sock_prop_cb, &ctx);
        assert(srv.clients[slot].fd == -1);
    }

    assert(ctx.count == expected);
    assert(ctx.valid_adds == expected);
    ipc_server_close(&srv);
    rmdir(dir);
}

/* 10. Randomized UI render & hit-test fuzzing across ALL 4 modes */
static void prop_fuzz_ui(void) {
    kdown_state_t st;
    kdown_state_init(&st);
    kdown_state_set_download_dir(&st, "/home/user/Downloads");
    rules_set_ext_rule(&st.settings, "pdf", "/home/user/Documents/PDF");
    rules_set_ext_rule(&st.settings, "iso", "/home/user/Downloads/ISO");
    rules_set_ext_rule(&st.settings, "tar.gz", "/home/user/Downloads/Tarballs");

    for (int i = 0; i < 8; i++) {
        kdown_candidate_t c = {0};
        snprintf(c.url, sizeof(c.url), "https://example.com/c/%d", i);
        snprintf(c.title, sizeof(c.title), "Candidate #%d", i);
        snprintf(c.filename, sizeof(c.filename), "file_%d.pdf", i);
        snprintf(c.dest_dir, sizeof(c.dest_dir), "/home/user/Documents/PDF");
        snprintf(c.rule_label, sizeof(c.rule_label), ".pdf rule");
        snprintf(c.duration, sizeof(c.duration), "0%d:30", i);
        c.selected = (i & 1) != 0;
        c.kind = (i & 1) ? DL_KIND_FILE : DL_KIND_MEDIA;
        c.sub_known = (i % 3 != 0);
        c.thumb_known = (i % 3 != 1);
        c.has_thumbnail = (i % 2 == 0);
        if (i == 0) {
            c.sub_known = true;
            ytdlp_candidate_add_sub_lang(&c, "en", false);
            ytdlp_candidate_add_sub_lang(&c, "id", true);
        }
        kdown_state_add_candidate(&st, &c);

        kdown_dl_t *dl = (i & 1)
            ? kdown_state_add_file_download(&st, c.url, c.filename, c.dest_dir, c.rule_label)
            : kdown_state_add_download(&st, c.url, c.title, "/home/user/Videos",
                                       (kdown_quality_t)(i % QUAL_COUNT));
        dl->status = (kdown_dl_status_t)(i % 5);
        dl->percent = (float)(i * 14);
    }

    uint32_t *px = malloc(900u * 600u * sizeof(uint32_t));
    assert(px != NULL);

    for (int iter = 0; iter < 120; iter++) {
        int w = 1 + (int)rng_u32(900);
        int h = 1 + (int)rng_u32(600);
        int scale = 1 + (int)rng_u32(3);
        st.mode = (kdown_mode_t)rng_u32(4);
        st.picker_kind = (kdown_dl_kind_t)rng_u32(2);
        st.quality = (kdown_quality_t)rng_u32(QUAL_COUNT);
        st.dl_opts.video_fmt = (kdown_video_fmt_t)rng_u32(VID_FMT_COUNT);
        st.dl_opts.audio_fmt = (kdown_audio_fmt_t)rng_u32(AUD_FMT_COUNT);
        st.dl_opts.sub_mode = (kdown_sub_mode_t)rng_u32(SUB_COUNT);
        st.dl_opts.embed_metadata = (rng_u32(2) == 1);
        st.dl_opts.embed_thumbnail = (rng_u32(2) == 1);
        st.picker_opts_open = (rng_u32(2) == 1);
        st.has_ffmpeg = (rng_u32(2) == 1);
        st.has_ffmpeg_checked = true;
        st.settings.privacy.mode = (kdown_privacy_mode_t)rng_u32(PRIV_COUNT);
        st.privacy_proxy_ok = (rng_u32(2) == 1);
        st.settings_sel = rng_u32((uint32_t)kdown_settings_row_count(&st));
        st.edit_target = (rng_u32(4) == 0)
            ? (kdown_edit_target_t)(1 + rng_u32(7))
            : EDIT_NONE;
        if (st.edit_target != EDIT_NONE) {
            snprintf(st.edit_prompt, sizeof(st.edit_prompt), "Prompt %d:", iter);
            snprintf(st.edit_buf, sizeof(st.edit_buf), "/tmp/path_%d", iter);
        }
        ui_render(px, w, h, w, scale, &st);

        size_t srows = kdown_settings_row_count(&st);
        for (int h_i = 0; h_i < 20; h_i++) {
            int x = (int)rng_u32((uint32_t)(w + 40)) - 20;
            int y = (int)rng_u32((uint32_t)(h + 40)) - 20;
            kdown_hit_t hit = ui_hit_test(w, h, scale, &st, x, y);
            if (hit.kind == HIT_QUALITY_PILL) {
                assert(hit.index >= 0 && hit.index < QUAL_COUNT);
            }
            if (hit.kind == HIT_VIDEO_FMT_PILL) {
                assert(hit.index >= 0 && hit.index < VID_FMT_COUNT);
            }
            if (hit.kind == HIT_AUDIO_FMT_PILL) {
                assert(hit.index >= 0 && hit.index < AUD_FMT_COUNT);
            }
            if (hit.kind == HIT_SUB_MODE_PILL) {
                assert(hit.index >= 0 && hit.index < SUB_COUNT);
            }
            if (hit.kind == HIT_SUB_LANG_BTN) {
                assert(st.picker_kind == DL_KIND_MEDIA);
            }
            if (hit.kind == HIT_CAND_ROW) {
                assert(hit.index >= 0 && (size_t)hit.index < st.cand_count);
            }
            if (hit.kind == HIT_DL_ROW) {
                assert(hit.index >= 0 && (size_t)hit.index < st.dl_count);
            }
            if (hit.kind == HIT_SETTINGS_ROW) {
                assert(hit.index >= 0 && (size_t)hit.index < srows);
            }
            if (hit.kind == HIT_SETTINGS_DEL_BTN) {
                assert(hit.index >= 0 && (size_t)hit.index < st.settings.ext_rule_count);
            }
        }
        (void)ui_visible_rows(h, scale, st.mode);
    }

    free(px);
    kdown_state_free(&st);
}

int main(void) {
    const char *seed_env = getenv("SEED");
    if (seed_env && *seed_env) {
        g_rng = strtoull(seed_env, NULL, 0);
    }
    printf("Running kdown property tests (SEED=0x%llx):\n",
           (unsigned long long)g_rng);

    prop_state_downloads_model();
    printf("  [PASS] prop_state_downloads_model\n");
    prop_candidates_unique();
    printf("  [PASS] prop_candidates_unique\n");
    prop_fuzz_config();
    printf("  [PASS] prop_fuzz_config\n");
    prop_fuzz_ipc_json();
    printf("  [PASS] prop_fuzz_ipc_json\n");
    prop_fuzz_ytdlp();
    printf("  [PASS] prop_fuzz_ytdlp\n");
    prop_fuzz_rules();
    printf("  [PASS] prop_fuzz_rules\n");
    prop_fuzz_curl_and_privacy();
    printf("  [PASS] prop_fuzz_curl_and_privacy\n");
    prop_fuzz_picker_uri();
    printf("  [PASS] prop_fuzz_picker_uri\n");
    prop_ipc_split_writes();
    printf("  [PASS] prop_ipc_split_writes\n");
    prop_fuzz_ui();
    printf("  [PASS] prop_fuzz_ui\n");

    printf("All 10 property & fuzz suites passed (0 [XFAIL]).\n");
    return 0;
}
