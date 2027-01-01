#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <conio.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_engine.h"
#include "tirava_models.h"
#include "tirava_sys.h"

static volatile LONG g_ctrl_c = 0;

static BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_ctrl_c, 1);
        return TRUE;
    }
    return FALSE;
}

static void print_words(const tirava_word_list_t *list) {
    for (size_t i = 0; i < list->count; i++) {
        const tirava_word_t *w = &list->items[i];
        if (i > 0 && !w->join) {
            fputc(' ', stdout);
        }
        fputs(w->text ? w->text : "", stdout);
    }
}

static void print_usage(const char *exe) {
    printf("Tirava CLI v%s\n\nUsage:\n", TIRAVA_VERSION);
    printf("  %s --info\n", exe);
    printf("  %s --list-devices\n", exe);
    printf("  %s --live [--model path.tzf] [--vad silero_vad.onnx] [--lang fa] [--device N] [--beam 0|1|4] [--low-cpu] [--threads N]\n", exe);
    printf("  %s --file <audio_or_video> [--model path.tzf] [--vad silero_vad.onnx] [--lang fa] [--beam 0|1|4] [--threads N]\n", exe);
    printf("  %s --download <id> (e.g. en-fa, ar, tr-az, tinypar)\n", exe);
    printf("  %s --list-models\n", exe);
    printf("\nSupported --file formats:\n");
    printf("  wav, mp3, flac, m4a, mp4, mkv, mov, webm, aac, wma, ogg\n");
    printf("\nDefaults:\n");
    printf("  --model models/fa.tzf\n");
    printf("  --vad   models/silero_vad.onnx\n");
    printf("  --lang  fa\n");
    printf("  --beam  0 (default: 4; pass 1 for fastest greedy)\n");
}

static void cmd_info(void) {
    tirava_cpu_info_t cpu;
    tirava_sys_detect_cpu(&cpu);
    printf("Tirava CLI version    : %s\n", TIRAVA_VERSION);
    printf("Backend C API version : %u\n", tirava_engine_backend_version());
    printf("Logical CPUs          : %u\n", cpu.logical_cpus);
    printf("Physical P-cores      : %u\n", cpu.physical_pcores);
    printf("Hybrid topology       : %s\n", cpu.is_hybrid ? "yes" : "no");
    printf("P-core CPU set IDs    : %u\n", cpu.pcore_cpu_set_count);
    printf("Recommended threads   : %u\n", cpu.recommended_threads);
}

static void cmd_list_devices(void) {
    tirava_audio_device_t devs[64];
    size_t total = tirava_audio_list_capture_devices(devs, 64);
    printf("WASAPI capture devices (%zu):\n", total);
    size_t shown = (total < 64) ? total : 64;
    for (size_t i = 0; i < shown; i++) {
        printf("  [%u] %s%s\n", devs[i].index, devs[i].name, devs[i].is_default ? " (default)" : "");
    }
}

int main(int argc, char **argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    bool mode_info = false;
    bool mode_list = false;
    bool mode_live = false;
    bool mode_list_models = false;
    const char *download_id = NULL;
    const char *file_path = NULL;
    const char *model_path = "models/fa.tzf";
    const char *vad_path = "models/silero_vad.onnx";
    const char *para_path = NULL;
    const char *lang = "fa";
    int32_t device_index = -1;
    uint32_t beam = 0;
    bool low_cpu = false;
    uint32_t threads = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--help") == 0 || strcmp(a, "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(a, "--info") == 0) {
            mode_info = true;
        } else if (strcmp(a, "--list-devices") == 0) {
            mode_list = true;
        } else if (strcmp(a, "--live") == 0) {
            mode_live = true;
        } else if (strcmp(a, "--list-models") == 0) {
            mode_list_models = true;
        } else if (strcmp(a, "--download") == 0 && i + 1 < argc) {
            download_id = argv[++i];
        } else if (strcmp(a, "--low-cpu") == 0) {
            low_cpu = true;
        } else if (strcmp(a, "--file") == 0 && i + 1 < argc) {
            file_path = argv[++i];
        } else if (strcmp(a, "--model") == 0 && i + 1 < argc) {
            model_path = argv[++i];
        } else if (strcmp(a, "--vad") == 0 && i + 1 < argc) {
            vad_path = argv[++i];
        } else if (strcmp(a, "--para") == 0 && i + 1 < argc) {
            para_path = argv[++i];
        } else if (strcmp(a, "--lang") == 0 && i + 1 < argc) {
            lang = argv[++i];
        } else if (strcmp(a, "--device") == 0 && i + 1 < argc) {
            device_index = (int32_t)strtol(argv[++i], NULL, 10);
        } else if (strcmp(a, "--beam") == 0 && i + 1 < argc) {
            beam = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(a, "--threads") == 0 && i + 1 < argc) {
            threads = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "Unknown or incomplete option: %s\n\n", a);
            print_usage(argv[0]);
            return 1;
        }
    }

    if (mode_info) {
        cmd_info();
        if (!mode_list && !mode_live && !file_path && !mode_list_models && !download_id) return 0;
    }
    if (mode_list) {
        cmd_list_devices();
        if (!mode_live && !file_path && !mode_list_models && !download_id) return 0;
    }
    if (mode_list_models) {
        size_t n = tirava_model_catalog_count();
        printf("Available models (%zu):\n", n);
        for (size_t i = 0; i < n; i++) {
            const tirava_model_entry_t *e = tirava_model_catalog_get(i);
            printf("  %-22s  ~%4.1f MiB  %s\n", e->id, e->approx_mib, e->title);
        }
        if (!mode_live && !file_path && !download_id) return 0;
    }
    if (download_id) {
        const tirava_model_entry_t *e = tirava_model_catalog_find(download_id);
        if (!e) {
            fprintf(stderr, "Unknown model id: %s (use --list-models)\n", download_id);
            return 1;
        }
        tirava_downloader_t *dl = tirava_downloader_create(NULL, NULL);
        char derr[256];
        if (!tirava_downloader_start(dl, "models", e, !e->is_extra, derr, sizeof derr)) {
            fprintf(stderr, "Failed to start download: %s\n", derr);
            tirava_downloader_destroy(dl);
            return 1;
        }
        tirava_dl_status_t st;
        bool cancel_sent = false;
        for (;;) {
            if (g_ctrl_c && !cancel_sent) {
                cancel_sent = true;
                tirava_downloader_cancel(dl);
            }
            tirava_downloader_status(dl, &st);
            if (st.stage == TIRAVA_DL_DOWNLOADING) {
                printf("\rDownloading %s... %5.1f%%", st.filename, st.progress * 100.0f);
                fflush(stdout);
            } else if (st.stage == TIRAVA_DL_EXTRACTING) {
                printf("\rExtracting & verifying %s...     ", st.filename);
                fflush(stdout);
            } else {
                break;
            }
            Sleep(100);
        }
        printf("\n");
        int rc = (st.stage == TIRAVA_DL_DONE) ? 0 : 1;
        if (rc == 0) {
            printf("Saved: %s\n", st.dest_path);
        } else {
            fprintf(stderr, "Download failed: %s\n", st.error[0] ? st.error : "canceled");
        }
        tirava_downloader_destroy(dl);
        return rc;
    }
    if (!mode_live && !file_path) {
        print_usage(argv[0]);
        return 0;
    }

    char err[512];
    err[0] = '\0';

    tirava_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.tirava_model_path = model_path;
    cfg.vad_model_path = vad_path;
    cfg.para_model_path = para_path;
    cfg.threads = threads;
    cfg.pin_pcores = true;

    double load_t0 = tirava_sys_monotonic_sec();
    tirava_engine_t *eng = tirava_engine_create(&cfg, err, sizeof(err));
    if (!eng) {
        fprintf(stderr, "Failed to initialize ASR engine: %s\n", err[0] ? err : "unknown error");
        return 1;
    }
    double load_ms = (tirava_sys_monotonic_sec() - load_t0) * 1000.0;

    const tirava_cpu_info_t *cpu = tirava_engine_cpu_info(eng);
    uint32_t effective_threads = (threads > 0) ? threads : cpu->recommended_threads;
    printf("Loaded model in %.1f ms (chunk=%u ms, threads=%u, hybrid=%s, langs=",
           load_ms, tirava_engine_chunk_ms(eng), effective_threads, cpu->is_hybrid ? "yes" : "no");
    uint32_t lcount = tirava_engine_lang_count(eng);
    for (uint32_t i = 0; i < lcount; i++) {
        printf("%s%s", (i > 0) ? "," : "", tirava_engine_lang(eng, i));
    }
    printf(")\n");

    int exit_code = 0;

    if (mode_live) {
        tirava_live_opts_t opts;
        memset(&opts, 0, sizeof(opts));
        opts.lang = lang;
        opts.device_index = device_index;
        opts.beam = beam;
        opts.low_cpu = low_cpu;

        if (!tirava_engine_start_live(eng, &opts, err, sizeof(err))) {
            fprintf(stderr, "Failed to start live session: %s\n", err[0] ? err : "unknown error");
            tirava_engine_destroy(eng);
            return 1;
        }

        printf("Listening (lang=%s, beam=%u, low_cpu=%s). Press Enter or Ctrl+C to stop...\n",
               lang, (beam > 0) ? beam : 4u, low_cpu ? "true" : "false");
        fflush(stdout);

        bool stop_sent = false;
        bool done = false;
        while (!done) {
            if (!stop_sent && (InterlockedCompareExchange(&g_ctrl_c, 0, 0) != 0)) {
                tirava_engine_stop_live(eng);
                stop_sent = true;
            }
            if (!stop_sent && _kbhit()) {
                int ch = _getch();
                if (ch == '\r' || ch == '\n' || ch == 3) {
                    tirava_engine_stop_live(eng);
                    stop_sent = true;
                }
            }

            tirava_event_t ev;
            if (!tirava_engine_wait_event(eng, &ev, 50)) {
                continue;
            }
            switch (ev.type) {
                case TIRAVA_EVENT_PARTIAL:
                    fputs("\r[partial] ", stdout);
                    print_words(&ev.open);
                    if (ev.open.count > 0 && ev.tail.count > 0) fputc(' ', stdout);
                    print_words(&ev.tail);
                    fputs("          ", stdout);
                    fflush(stdout);
                    break;
                case TIRAVA_EVENT_COMMIT:
                    fputs("\r[commit ] ", stdout);
                    print_words(&ev.words);
                    fputs("\n", stdout);
                    fflush(stdout);
                    break;
                case TIRAVA_EVENT_REPLACE:
                    fputs("\n[replace] ", stdout);
                    print_words(&ev.words);
                    fputs("\n", stdout);
                    fflush(stdout);
                    break;
                case TIRAVA_EVENT_EOU:
                    printf("\n[eou    ] at=%.2fs p=%.3f\n", ev.at, ev.prob);
                    fflush(stdout);
                    break;
                case TIRAVA_EVENT_ERROR:
                    fprintf(stderr, "\n[error  ] %s\n", ev.message ? ev.message : "unknown");
                    exit_code = 1;
                    done = true;
                    break;
                case TIRAVA_EVENT_LIVE_STOPPED:
                    printf("\nLive session stopped.\n");
                    done = true;
                    break;
                default:
                    break;
            }
            tirava_event_free(&ev);
        }
    } else if (file_path) {
        tirava_file_opts_t opts;
        memset(&opts, 0, sizeof(opts));
        opts.audio_path = file_path;
        opts.lang = lang;
        opts.beam = beam;

        if (!tirava_engine_transcribe_file(eng, &opts, err, sizeof(err))) {
            fprintf(stderr, "Failed to start file transcription: %s\n", err[0] ? err : "unknown error");
            tirava_engine_destroy(eng);
            return 1;
        }

        bool done = false;
        while (!done) {
            if (InterlockedCompareExchange(&g_ctrl_c, 0, 0) != 0) {
                tirava_engine_cancel(eng);
            }

            tirava_event_t ev;
            if (!tirava_engine_wait_event(eng, &ev, 50)) {
                continue;
            }
            switch (ev.type) {
                case TIRAVA_EVENT_FILE_CHUNK: {
                    float t0 = (ev.words.count > 0) ? ev.words.items[0].start : ev.position_sec;
                    float t1 = (ev.words.count > 0) ? ev.words.items[ev.words.count - 1].end : ev.position_sec;
                    printf("[%5.1f%% %6.2f-%6.2fs] ", ev.progress * 100.0f, t0, t1);
                    print_words(&ev.words);
                    fputs("\n", stdout);
                    fflush(stdout);
                    break;
                }
                case TIRAVA_EVENT_FILE_DONE: {
                    double rtf = (ev.elapsed_sec > 0.0) ? (ev.audio_sec / ev.elapsed_sec) : 0.0;
                    printf("Done: audio=%.2fs, elapsed=%.3fs, speed=%.1fx realtime\n",
                           ev.audio_sec, ev.elapsed_sec, rtf);
                    done = true;
                    break;
                }
                case TIRAVA_EVENT_ERROR:
                    fprintf(stderr, "[error] %s\n", ev.message ? ev.message : "unknown");
                    exit_code = 1;
                    done = true;
                    break;
                default:
                    break;
            }
            tirava_event_free(&ev);
        }
    }

    tirava_engine_destroy(eng);
    return exit_code;
}
