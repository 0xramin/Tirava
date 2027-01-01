#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#include <process.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tirava_models.h"

#define TIRAVA_MAX_DL_BYTES (256u * 1024u * 1024u)

/* ------------------------------------------------------------------------ */
/* Complete catalog of speech models (38 packs / 75 languages)              */
/* ------------------------------------------------------------------------ */

static const tirava_model_entry_t kModelCatalog[] = {
    { "fa", "fa.tzf", "Persian (Farsi)", "Persian, Farsi, fa", 34.2f, false },
    { "en-fa", "en-fa.tzf", "English & Persian", "English, Persian, Farsi, en, fa", 34.2f, false },
    { "en-es-it-pt", "en-es-it-pt.tzf", "English, Spanish, Italian, Portuguese", "English, Spanish, Italian, Portuguese, en, es, it, pt", 30.7f, false },
    { "en-ru-uk", "en-ru-uk.tzf", "English, Russian, Ukrainian", "English, Russian, Ukrainian, en, ru, uk", 31.9f, false },
    { "fr-de", "fr-de.tzf", "French & German", "French, German, fr, de", 30.8f, false },
    { "ar", "ar.tzf", "Arabic", "Arabic, ar", 29.8f, false },
    { "tr-az", "tr-az.tzf", "Turkish & Azerbaijani", "Turkish, Azerbaijani, Azeri, tr, az", 29.9f, false },
    { "zh", "zh.tzf", "Chinese (Simplified & Traditional)", "Chinese, Mandarin, zh, zh-Hans, zh-Hant", 35.5f, false },
    { "ja", "ja.tzf", "Japanese", "Japanese, Kanji, Hiragana, Katakana, ja", 37.0f, false },
    { "ko", "ko.tzf", "Korean", "Korean, ko", 36.0f, false },
    { "hi-mr-ur", "hi-mr-ur.tzf", "Hindi, Marathi, Urdu", "Hindi, Marathi, Urdu, hi, mr, ur", 30.4f, false },
    { "nl-sv-no-da-is-af", "nl-sv-no-da-is-af.tzf", "Dutch & Nordic / Afrikaans", "Dutch, Swedish, Norwegian, Danish, Icelandic, Afrikaans, nl, sv, no, da, is, af", 36.5f, false },
    { "pl-cs-sk", "pl-cs-sk.tzf", "Polish, Czech, Slovak", "Polish, Czech, Slovak, pl, cs, sk", 30.3f, false },
    { "bg-sr-hr-bs-sl-mk", "bg-sr-hr-bs-sl-mk.tzf", "South Slavic Languages", "Bulgarian, Serbian, Croatian, Bosnian, Slovenian, Macedonian, bg, sr, hr, bs, sl, mk", 35.1f, false },
    { "hu-fi-et", "hu-fi-et.tzf", "Hungarian, Finnish, Estonian", "Hungarian, Finnish, Estonian, hu, fi, et", 36.0f, false },
    { "ro-sq", "ro-sq.tzf", "Romanian & Albanian", "Romanian, Albanian, ro, sq", 35.1f, false },
    { "el", "el.tzf", "Greek", "Greek, el", 34.2f, false },
    { "he", "he.tzf", "Hebrew", "Hebrew, he", 36.0f, false },
    { "ku", "ku.tzf", "Kurdish (Kurmanji & Sorani)", "Kurdish, Kurmanji, Sorani, ku", 35.1f, false },
    { "id-ms", "id-ms.tzf", "Indonesian & Malay", "Indonesian, Malay, id, ms", 29.9f, false },
    { "vi", "vi.tzf", "Vietnamese", "Vietnamese, vi", 35.1f, false },
    { "th-lo", "th-lo.tzf", "Thai & Lao", "Thai, Lao, th, lo", 35.1f, false },
    { "yue", "yue.tzf", "Cantonese", "Cantonese, yue", 37.9f, false },
    { "bn", "bn.tzf", "Bengali", "Bengali, Bangla, bn", 34.2f, false },
    { "gu-bn-pa-si-or-as", "gu-bn-pa-si-or-as.tzf", "Indic Pack (GU/BN/PA/SI/OR/AS)", "Gujarati, Bengali, Punjabi, Sinhala, Odia, Assamese, gu, bn, pa, si, or, as", 36.5f, false },
    { "ta-te-kn-ml", "ta-te-kn-ml.tzf", "Dravidian Pack (TA/TE/KN/ML)", "Tamil, Telugu, Kannada, Malayalam, ta, te, kn, ml", 37.0f, false },
    { "uz", "uz.tzf", "Uzbek (Latin, Mixed, Cyrillic)", "Uzbek, uz", 32.6f, false },
    { "tg", "tg.tzf", "Tajik", "Tajik, tg", 35.0f, false },
    { "tk", "tk.tzf", "Turkmen", "Turkmen, tk", 35.1f, false },
    { "kk-ky", "kk-ky.tzf", "Kazakh & Kyrgyz", "Kazakh, Kyrgyz, kk, ky", 36.0f, false },
    { "tt-ba", "tt-ba.tzf", "Tatar & Bashkir", "Tatar, Bashkir, tt, ba", 36.0f, false },
    { "ka-hy", "ka-hy.tzf", "Georgian & Armenian", "Georgian, Armenian, ka, hy", 35.1f, false },
    { "be", "be.tzf", "Belarusian", "Belarusian, be", 35.1f, false },
    { "lt-lv", "lt-lv.tzf", "Lithuanian & Latvian", "Lithuanian, Latvian, lt, lv", 35.1f, false },
    { "mn", "mn.tzf", "Mongolian", "Mongolian, mn", 35.0f, false },
    { "am", "am.tzf", "Amharic", "Amharic, am", 35.0f, false },
    { "my", "my.tzf", "Burmese", "Burmese, Myanmar, my", 34.2f, false },
    { "en-km", "en-km.tzf", "English & Khmer", "English, Khmer, Cambodian, en, km", 28.7f, false },
    { "tinypar", "tinypar.tpar", "Paragraph Splitter", "Optional paragraph & line break formatter, tpar", 0.7f, true }
};

#define CATALOG_COUNT (sizeof(kModelCatalog) / sizeof(kModelCatalog[0]))

size_t tirava_model_catalog_count(void) {
    return CATALOG_COUNT;
}

const tirava_model_entry_t *tirava_model_catalog_get(size_t index) {
    if (index >= CATALOG_COUNT) return NULL;
    return &kModelCatalog[index];
}

const tirava_model_entry_t *tirava_model_catalog_find(const char *id_or_filename) {
    if (!id_or_filename || !id_or_filename[0]) return NULL;
    for (size_t i = 0; i < CATALOG_COUNT; i++) {
        if (_stricmp(kModelCatalog[i].id, id_or_filename) == 0 ||
            _stricmp(kModelCatalog[i].filename, id_or_filename) == 0) {
            return &kModelCatalog[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------------ */
/* UTF-8 / Win32 helpers                                                    */
/* ------------------------------------------------------------------------ */

static bool utf8_to_wide(const char *utf8, wchar_t *out, int cap) {
    if (!utf8 || !out || cap <= 0) return false;
    out[0] = L'\0';
    return MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, cap) > 0;
}

static bool file_exists_w(const wchar_t *wpath) {
    DWORD attr = GetFileAttributesW(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

bool tirava_model_delete_file(const char *utf8_path) {
    if (!utf8_path || !utf8_path[0]) return false;
    wchar_t wpath[1024];
    if (!utf8_to_wide(utf8_path, wpath, 1024)) return false;
    return DeleteFileW(wpath) != FALSE;
}

/* ------------------------------------------------------------------------ */
/* Pure C99 IEEE 802.3 CRC32 + RFC 1952 Gzip / RFC 1951 DEFLATE inflater    */
/* ------------------------------------------------------------------------ */

static uint32_t g_crc32_table[256];
static INIT_ONCE g_crc32_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_crc32_table(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc32_table[i] = c;
    }
    return TRUE;
}

static uint32_t crc32_calc(const uint8_t *data, size_t len) {
    InitOnceExecuteOnce(&g_crc32_once, init_crc32_table, NULL, NULL);
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        c = g_crc32_table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

#define INF_MAX_OUT (512u * 1024u * 1024u)
#define INF_FAST_BITS 9

typedef struct inf_huff {
    uint16_t count[16];
    uint16_t symbol[288];
    uint16_t fast[1u << INF_FAST_BITS];
} inf_huff_t;

typedef struct inf_state {
    const uint8_t *src;
    const uint8_t *src_end;
    uint32_t bits;
    int nbits;

    uint8_t *out;
    size_t out_len;
    size_t out_cap;
} inf_state_t;

static int inf_bits(inf_state_t *s, int need) {
    uint32_t v = s->bits;
    while (s->nbits < need) {
        if (s->src >= s->src_end) return -1;
        v |= ((uint32_t)(*s->src++)) << s->nbits;
        s->nbits += 8;
    }
    s->bits = (need < 32) ? (v >> need) : 0u;
    s->nbits -= need;
    return (int)(v & ((1u << need) - 1u));
}

static bool inf_reserve(inf_state_t *s, size_t add) {
    if (add > INF_MAX_OUT || s->out_len > INF_MAX_OUT - add) return false;
    size_t need = s->out_len + add;
    if (need <= s->out_cap) return true;
    size_t new_cap = (s->out_cap > 0) ? s->out_cap : (1024u * 1024u);
    while (new_cap < need) {
        if (new_cap >= INF_MAX_OUT / 2u) {
            new_cap = INF_MAX_OUT;
            break;
        }
        new_cap *= 2u;
    }
    uint8_t *nb = (uint8_t *)realloc(s->out, new_cap);
    if (!nb) return false;
    s->out = nb;
    s->out_cap = new_cap;
    return true;
}

static bool inf_build_huff(inf_huff_t *h, const uint8_t *lens, int n) {
    uint16_t offs[16];
    memset(h, 0, sizeof *h);
    for (int i = 0; i < n; i++) {
        if (lens[i] < 16) h->count[lens[i]]++;
    }
    h->count[0] = 0;
    int left = 1;
    for (int l = 1; l <= 15; l++) {
        left <<= 1;
        left -= h->count[l];
        if (left < 0) return false;
    }
    offs[1] = 0;
    for (int i = 1; i < 15; i++) {
        offs[i + 1] = (uint16_t)(offs[i] + h->count[i]);
    }
    for (int i = 0; i < n; i++) {
        if (lens[i] > 0 && lens[i] < 16) {
            h->symbol[offs[lens[i]]++] = (uint16_t)i;
        }
    }

    int code = 0;
    int idx = 0;
    for (int l = 1; l <= INF_FAST_BITS; l++) {
        for (int k = 0; k < h->count[l]; k++, code++, idx++) {
            if (code >= (1 << l)) return false;
            int rev = 0;
            for (int b = 0; b < l; b++) {
                rev |= ((code >> b) & 1) << (l - 1 - b);
            }
            for (int f = rev; f < (1 << INF_FAST_BITS); f += (1 << l)) {
                h->fast[f] = (uint16_t)(h->symbol[idx] | (l << 12));
            }
        }
        code <<= 1;
    }
    return true;
}

static int inf_decode(inf_state_t *s, const inf_huff_t *h) {
    while (s->nbits <= 24 && s->src < s->src_end) {
        s->bits |= ((uint32_t)(*s->src++)) << s->nbits;
        s->nbits += 8;
    }
    uint16_t e = h->fast[s->bits & ((1u << INF_FAST_BITS) - 1u)];
    if (e && (int)(e >> 12) <= s->nbits) {
        s->bits >>= (e >> 12);
        s->nbits -= (int)(e >> 12);
        return (int)(e & 0x0FFFu);
    }

    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len < 16; len++) {
        int b = inf_bits(s, 1);
        if (b < 0) return -1;
        code |= b;
        int cnt = h->count[len];
        if (code - cnt < first) {
            return (int)h->symbol[index + (code - first)];
        }
        index += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    return -1;
}

static bool inf_codes(inf_state_t *s, const inf_huff_t *lit, const inf_huff_t *dist) {
    static const uint16_t lbase[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
    };
    static const uint8_t lext[29] = {
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
        3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
    };
    static const uint16_t dbase[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
        257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
    };
    static const uint8_t dext[30] = {
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
        7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
    };

    for (;;) {
        int sym = inf_decode(s, lit);
        if (sym < 0) return false;
        if (sym < 256) {
            if (!inf_reserve(s, 1)) return false;
            s->out[s->out_len++] = (uint8_t)sym;
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            int ex = lext[sym];
            int exv = (ex > 0) ? inf_bits(s, ex) : 0;
            if (exv < 0) return false;
            size_t len = (size_t)lbase[sym] + (size_t)exv;

            int dsym = inf_decode(s, dist);
            if (dsym < 0 || dsym >= 30) return false;
            int dex = dext[dsym];
            int dexv = (dex > 0) ? inf_bits(s, dex) : 0;
            if (dexv < 0) return false;
            size_t dval = (size_t)dbase[dsym] + (size_t)dexv;
            if (dval == 0 || dval > s->out_len) return false;

            if (!inf_reserve(s, len)) return false;
            for (size_t i = 0; i < len; i++) {
                s->out[s->out_len] = s->out[s->out_len - dval];
                s->out_len++;
            }
        }
    }
}

static bool inf_fixed(inf_state_t *s) {
    uint8_t lens[288];
    for (int i = 0; i <= 143; i++) lens[i] = 8;
    for (int i = 144; i <= 255; i++) lens[i] = 9;
    for (int i = 256; i <= 279; i++) lens[i] = 7;
    for (int i = 280; i <= 287; i++) lens[i] = 8;
    inf_huff_t lit;
    if (!inf_build_huff(&lit, lens, 288)) return false;

    uint8_t dlens[32];
    for (int i = 0; i < 32; i++) dlens[i] = 5;
    inf_huff_t dist;
    if (!inf_build_huff(&dist, dlens, 32)) return false;

    return inf_codes(s, &lit, &dist);
}

static bool inf_dynamic(inf_state_t *s) {
    static const uint8_t order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15
    };
    int hlit = inf_bits(s, 5);
    int hdist = inf_bits(s, 5);
    int hclen = inf_bits(s, 4);
    if (hlit < 0 || hdist < 0 || hclen < 0) return false;
    int nlit = hlit + 257;
    int ndist = hdist + 1;
    int ncode = hclen + 4;
    if (nlit > 286 || ndist > 30) return false;

    uint8_t clens[19];
    memset(clens, 0, sizeof clens);
    for (int i = 0; i < ncode; i++) {
        int v = inf_bits(s, 3);
        if (v < 0) return false;
        clens[order[i]] = (uint8_t)v;
    }
    inf_huff_t chuff;
    if (!inf_build_huff(&chuff, clens, 19)) return false;

    uint8_t lens[320];
    memset(lens, 0, sizeof lens);
    int total = nlit + ndist;
    int i = 0;
    while (i < total) {
        int sym = inf_decode(s, &chuff);
        if (sym < 0) return false;
        if (sym < 16) {
            lens[i++] = (uint8_t)sym;
        } else if (sym == 16) {
            if (i == 0) return false;
            int ex = inf_bits(s, 2);
            if (ex < 0) return false;
            int rep = 3 + ex;
            uint8_t prev = lens[i - 1];
            if (i + rep > total) return false;
            for (int r = 0; r < rep; r++) lens[i++] = prev;
        } else if (sym == 17) {
            int ex = inf_bits(s, 3);
            if (ex < 0) return false;
            int rep = 3 + ex;
            if (i + rep > total) return false;
            for (int r = 0; r < rep; r++) lens[i++] = 0;
        } else if (sym == 18) {
            int ex = inf_bits(s, 7);
            if (ex < 0) return false;
            int rep = 11 + ex;
            if (i + rep > total) return false;
            for (int r = 0; r < rep; r++) lens[i++] = 0;
        } else {
            return false;
        }
    }

    if (lens[256] == 0) return false;

    inf_huff_t lit, dist;
    if (!inf_build_huff(&lit, lens, nlit)) return false;
    if (!inf_build_huff(&dist, lens + nlit, ndist)) return false;
    return inf_codes(s, &lit, &dist);
}

static bool gzip_decompress(const uint8_t *gz, size_t gz_len, uint8_t **out_buf, size_t *out_len,
                            const volatile LONG *cancel_req, char *err, size_t err_len) {
    *out_buf = NULL;
    *out_len = 0;

    if (gz_len < 18 || gz[0] != 0x1Fu || gz[1] != 0x8Bu || gz[2] != 8u) {
        snprintf(err, err_len, "Invalid gzip header.");
        return false;
    }

    uint8_t flg = gz[3];
    size_t pos = 10;
    if (flg & 0x04u) { /* FEXTRA */
        if (pos + 2 > gz_len) { snprintf(err, err_len, "Corrupt gzip extra field."); return false; }
        uint16_t xlen = (uint16_t)((uint16_t)gz[pos] | ((uint16_t)gz[pos + 1] << 8));
        pos += 2 + xlen;
    }
    if (flg & 0x08u) { /* FNAME */
        while (pos < gz_len && gz[pos] != 0) pos++;
        pos++;
    }
    if (flg & 0x10u) { /* FCOMMENT */
        while (pos < gz_len && gz[pos] != 0) pos++;
        pos++;
    }
    if (flg & 0x02u) { /* FHCRC */
        pos += 2;
    }
    if (pos + 8 > gz_len) {
        snprintf(err, err_len, "Truncated gzip payload.");
        return false;
    }

    size_t trailer_pos = gz_len - 8;
    uint32_t expected_crc = (uint32_t)gz[trailer_pos] |
                            ((uint32_t)gz[trailer_pos + 1] << 8) |
                            ((uint32_t)gz[trailer_pos + 2] << 16) |
                            ((uint32_t)gz[trailer_pos + 3] << 24);
    uint32_t isize_hint = (uint32_t)gz[trailer_pos + 4] |
                          ((uint32_t)gz[trailer_pos + 5] << 8) |
                          ((uint32_t)gz[trailer_pos + 6] << 16) |
                          ((uint32_t)gz[trailer_pos + 7] << 24);

    inf_state_t s;
    memset(&s, 0, sizeof s);
    s.src = gz + pos;
    s.src_end = gz + trailer_pos;

    size_t init_cap = 65536u;
    if (gz_len > 0 && gz_len <= (16u * 1024u * 1024u) / 4u) {
        size_t est = gz_len * 4u;
        if (est > init_cap) init_cap = est;
    } else if (gz_len > (16u * 1024u * 1024u) / 4u) {
        init_cap = 16u * 1024u * 1024u;
    }
    s.out = (uint8_t *)malloc(init_cap);
    if (!s.out) {
        snprintf(err, err_len, "Out of memory allocating decompression buffer.");
        return false;
    }
    s.out_cap = init_cap;

    int bfinal = 0;
    while (!bfinal) {
        if (cancel_req && InterlockedCompareExchange((volatile LONG *)cancel_req, 0, 0) != 0) {
            free(s.out);
            snprintf(err, err_len, "Canceled.");
            return false;
        }
        bfinal = inf_bits(&s, 1);
        int btype = inf_bits(&s, 2);
        if (bfinal < 0 || btype < 0) {
            free(s.out);
            snprintf(err, err_len, "Corrupt DEFLATE stream.");
            return false;
        }
        if (btype == 0) {
            /* Align to byte boundary */
            int drop = s.nbits & 7;
            if (drop > 0) {
                s.bits >>= drop;
                s.nbits -= drop;
            }
            /* Rewind any buffered whole bytes into src pointer */
            while (s.nbits >= 8) {
                s.src--;
                s.nbits -= 8;
            }
            s.bits = 0;
            if ((size_t)(s.src_end - s.src) < 4u) {
                free(s.out);
                snprintf(err, err_len, "Truncated stored DEFLATE block.");
                return false;
            }
            uint16_t len = (uint16_t)((uint16_t)s.src[0] | ((uint16_t)s.src[1] << 8));
            uint16_t nlen = (uint16_t)((uint16_t)s.src[2] | ((uint16_t)s.src[3] << 8));
            s.src += 4;
            if ((uint16_t)(len ^ nlen) != 0xFFFFu || (size_t)(s.src_end - s.src) < (size_t)len) {
                free(s.out);
                snprintf(err, err_len, "Invalid stored DEFLATE block.");
                return false;
            }
            if (!inf_reserve(&s, len)) {
                free(s.out);
                snprintf(err, err_len, "Out of memory inflating stored block.");
                return false;
            }
            memcpy(s.out + s.out_len, s.src, len);
            s.out_len += len;
            s.src += len;
        } else if (btype == 1) {
            if (!inf_fixed(&s)) {
                free(s.out);
                snprintf(err, err_len, "Corrupt fixed-Huffman block.");
                return false;
            }
        } else if (btype == 2) {
            if (!inf_dynamic(&s)) {
                free(s.out);
                snprintf(err, err_len, "Corrupt dynamic-Huffman block.");
                return false;
            }
        } else {
            free(s.out);
            snprintf(err, err_len, "Unsupported DEFLATE block type.");
            return false;
        }
    }

    uint32_t actual_crc = crc32_calc(s.out, s.out_len);
    if (actual_crc != expected_crc) {
        free(s.out);
        snprintf(err, err_len, "CRC32 checksum mismatch (corrupt download).");
        return false;
    }
    if ((uint32_t)(s.out_len & 0xFFFFFFFFu) != isize_hint) {
        free(s.out);
        snprintf(err, err_len, "Decompressed size mismatch (corrupt download).");
        return false;
    }

    *out_buf = s.out;
    *out_len = s.out_len;
    return true;
}

/* ------------------------------------------------------------------------ */
/* WinHTTP background downloader                                            */
/* ------------------------------------------------------------------------ */

typedef struct dl_job {
    char models_dir[1024];
    char id[64];
    char filename[128];
    bool also_fetch_vad;
} dl_job_t;

struct tirava_downloader {
    void (*on_update)(void *user);
    void *user;

    CRITICAL_SECTION lock;
    tirava_dl_status_t status;
    volatile LONG busy;
    volatile LONG cancel_req;
    HINTERNET active_request;
    HANDLE thread;
    dl_job_t active_job;
};

static void close_active_request(tirava_downloader_t *dl) {
    EnterCriticalSection(&dl->lock);
    HINTERNET req = dl->active_request;
    dl->active_request = NULL;
    LeaveCriticalSection(&dl->lock);
    if (req) {
        WinHttpCloseHandle(req);
    }
}

static void notify_ui(tirava_downloader_t *dl) {
    if (dl && dl->on_update) {
        dl->on_update(dl->user);
    }
}

static bool write_atomic_file(const wchar_t *dest_w, const uint8_t *data, size_t len,
                              const volatile LONG *cancel_req, char *err, size_t err_len) {
    wchar_t tmp_w[1216];
    int tn = _snwprintf(tmp_w, 1216, L"%s.tmp", dest_w);
    if (tn < 0 || tn >= 1216) {
        snprintf(err, err_len, "Destination path is too long.");
        return false;
    }

    HANDLE h = CreateFileW(tmp_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        snprintf(err, err_len, "Cannot create temp file (error %lu).", (unsigned long)GetLastError());
        return false;
    }

    size_t written_total = 0;
    while (written_total < len) {
        if (cancel_req && InterlockedCompareExchange((volatile LONG *)cancel_req, 0, 0) != 0) {
            CloseHandle(h);
            DeleteFileW(tmp_w);
            snprintf(err, err_len, "Canceled.");
            return false;
        }
        size_t chunk = len - written_total;
        if (chunk > (4u * 1024u * 1024u)) chunk = 4u * 1024u * 1024u;
        DWORD written = 0;
        if (!WriteFile(h, data + written_total, (DWORD)chunk, &written, NULL) || written == 0) {
            CloseHandle(h);
            DeleteFileW(tmp_w);
            snprintf(err, err_len, "Disk write failed (error %lu).", (unsigned long)GetLastError());
            return false;
        }
        written_total += written;
    }
    CloseHandle(h);

    if (!MoveFileExW(tmp_w, dest_w, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmp_w);
        snprintf(err, err_len, "Failed to finalize file (error %lu).", (unsigned long)GetLastError());
        return false;
    }
    return true;
}

static bool download_and_extract_one(tirava_downloader_t *dl, const wchar_t *dir_w, const char *filename,
                                     bool report_progress, char *err, size_t err_len) {
    wchar_t wfile[128];
    if (!utf8_to_wide(filename, wfile, 128)) {
        snprintf(err, err_len, "Invalid filename encoding.");
        return false;
    }

    wchar_t path_w[256];
    _snwprintf(path_w, 256, L"/dkaraush/tinyasr/main/models/%s.gz", wfile);
    path_w[255] = L'\0';

    HINTERNET hSession = WinHttpOpen(L"Tirava/1.0",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        snprintf(err, err_len, "WinHttpOpen failed (error %lu).", (unsigned long)GetLastError());
        return false;
    }

    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(hSession, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof redir);
    WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 60000);

    HINTERNET hConnect = WinHttpConnect(hSession, L"raw.githubusercontent.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        snprintf(err, err_len, "Cannot connect to GitHub (error %lu).", (unsigned long)GetLastError());
        WinHttpCloseHandle(hSession);
        return false;
    }

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path_w,
                                            NULL, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        snprintf(err, err_len, "WinHttpOpenRequest failed (error %lu).", (unsigned long)GetLastError());
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    EnterCriticalSection(&dl->lock);
    bool already_canceled = (InterlockedCompareExchange(&dl->cancel_req, 0, 0) != 0);
    if (!already_canceled) {
        dl->active_request = hRequest;
    }
    LeaveCriticalSection(&dl->lock);
    if (already_canceled) {
        WinHttpCloseHandle(hRequest);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hRequest, NULL)) {
        snprintf(err, err_len, "Network request failed (error %lu).", (unsigned long)GetLastError());
        close_active_request(dl);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD http_code = 0;
    DWORD code_sz = sizeof http_code;
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &http_code, &code_sz, WINHTTP_NO_HEADER_INDEX);
    if (http_code != 200) {
        snprintf(err, err_len, "Server returned HTTP %lu.", (unsigned long)http_code);
        close_active_request(dl);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    wchar_t cl_buf[64];
    DWORD cl_sz = sizeof cl_buf;
    uint64_t total_bytes = 0;
    if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
        total_bytes = _wcstoui64(cl_buf, NULL, 10);
    }

    size_t cap = (total_bytes > 0 && total_bytes < 128u * 1024u * 1024u)
                 ? (size_t)total_bytes
                 : (4u * 1024u * 1024u);
    uint8_t *gz = (uint8_t *)malloc(cap);
    if (!gz) {
        snprintf(err, err_len, "Out of memory allocating download buffer.");
        close_active_request(dl);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    size_t got_total = 0;
    DWORD last_tick = GetTickCount();
    bool ok = true;

    for (;;) {
        if (InterlockedCompareExchange(&dl->cancel_req, 0, 0) != 0) {
            ok = false;
            break;
        }
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
            snprintf(err, err_len, "Connection interrupted (error %lu).", (unsigned long)GetLastError());
            ok = false;
            break;
        }
        if (avail == 0) break;

        DWORD to_read = (avail > 65536u) ? 65536u : avail;
        if ((size_t)to_read > TIRAVA_MAX_DL_BYTES - got_total) {
            snprintf(err, err_len, "Download exceeds safety limit.");
            ok = false;
            break;
        }

        if (got_total + (size_t)to_read > cap) {
            size_t need = got_total + (size_t)to_read;
            size_t new_cap = (cap <= TIRAVA_MAX_DL_BYTES / 2u) ? (cap * 2u) : TIRAVA_MAX_DL_BYTES;
            while (new_cap < need) {
                new_cap = (new_cap <= TIRAVA_MAX_DL_BYTES / 2u) ? (new_cap * 2u) : TIRAVA_MAX_DL_BYTES;
            }
            if (new_cap > TIRAVA_MAX_DL_BYTES) new_cap = TIRAVA_MAX_DL_BYTES;
            uint8_t *ngz = (uint8_t *)realloc(gz, new_cap);
            if (!ngz) {
                snprintf(err, err_len, "Out of memory growing download buffer.");
                ok = false;
                break;
            }
            gz = ngz;
            cap = new_cap;
        }

        DWORD read_now = 0;
        if (!WinHttpReadData(hRequest, gz + got_total, to_read, &read_now)) {
            snprintf(err, err_len, "Read failed (error %lu).", (unsigned long)GetLastError());
            ok = false;
            break;
        }
        if (read_now == 0) break;
        got_total += read_now;

        if (report_progress) {
            DWORD now = GetTickCount();
            if (now - last_tick >= 65) {
                last_tick = now;
                EnterCriticalSection(&dl->lock);
                dl->status.bytes_done = got_total;
                dl->status.bytes_total = total_bytes;
                dl->status.progress = (total_bytes > 0)
                                      ? ((float)((double)got_total / (double)total_bytes) * 0.90f)
                                      : 0.0f;
                LeaveCriticalSection(&dl->lock);
                notify_ui(dl);
            }
        }
    }

    close_active_request(dl);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (!ok) {
        free(gz);
        return false;
    }

    if (report_progress) {
        EnterCriticalSection(&dl->lock);
        dl->status.stage = TIRAVA_DL_EXTRACTING;
        dl->status.bytes_done = got_total;
        dl->status.bytes_total = total_bytes ? total_bytes : got_total;
        dl->status.progress = 0.92f;
        LeaveCriticalSection(&dl->lock);
        notify_ui(dl);
    }

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    if (!gzip_decompress(gz, got_total, &raw, &raw_len, &dl->cancel_req, err, err_len)) {
        free(gz);
        return false;
    }
    free(gz);

    wchar_t dest_w[1200];
    int dn = _snwprintf(dest_w, 1200, L"%s\\%s", dir_w, wfile);
    if (dn < 0 || dn >= 1200) {
        free(raw);
        snprintf(err, err_len, "Destination path is too long.");
        return false;
    }

    bool wrote = write_atomic_file(dest_w, raw, raw_len, &dl->cancel_req, err, err_len);
    free(raw);
    return wrote;
}

static unsigned __stdcall dl_thread_proc(void *param) {
    tirava_downloader_t *dl = (tirava_downloader_t *)param;
    dl_job_t job = dl->active_job;

    wchar_t dir_w[1024];
    if (!utf8_to_wide(job.models_dir, dir_w, 1024)) {
        EnterCriticalSection(&dl->lock);
        dl->status.stage = TIRAVA_DL_ERROR;
        snprintf(dl->status.error, sizeof dl->status.error, "Invalid models directory path.");
        dl->status.seq++;
        LeaveCriticalSection(&dl->lock);
        InterlockedExchange(&dl->busy, 0);
        notify_ui(dl);
        return 1;
    }
    CreateDirectoryW(dir_w, NULL);

    char err[256];
    err[0] = '\0';
    bool ok = download_and_extract_one(dl, dir_w, job.filename, true, err, sizeof err);

    if (ok && job.also_fetch_vad && InterlockedCompareExchange(&dl->cancel_req, 0, 0) == 0) {
        wchar_t vad_w[1200];
        int vn = _snwprintf(vad_w, 1200, L"%s\\silero_vad.onnx", dir_w);
        if (vn > 0 && vn < 1200 && !file_exists_w(vad_w)) {
            ok = download_and_extract_one(dl, dir_w, "silero_vad.onnx", false, err, sizeof err);
        }
    }

    bool canceled = (InterlockedCompareExchange(&dl->cancel_req, 0, 0) != 0);

    EnterCriticalSection(&dl->lock);
    if (canceled) {
        dl->status.stage = TIRAVA_DL_CANCELED;
        dl->status.error[0] = '\0';
    } else if (ok) {
        dl->status.stage = TIRAVA_DL_DONE;
        dl->status.progress = 1.0f;
        dl->status.error[0] = '\0';
    } else {
        dl->status.stage = TIRAVA_DL_ERROR;
        snprintf(dl->status.error, sizeof dl->status.error, "%s", err[0] ? err : "Download failed.");
    }
    dl->status.seq++;
    LeaveCriticalSection(&dl->lock);

    InterlockedExchange(&dl->busy, 0);
    notify_ui(dl);
    return ok ? 0 : 1;
}

tirava_downloader_t *tirava_downloader_create(void (*on_update)(void *user), void *user) {
    tirava_downloader_t *dl = (tirava_downloader_t *)calloc(1, sizeof(tirava_downloader_t));
    if (!dl) return NULL;
    dl->on_update = on_update;
    dl->user = user;
    InitializeCriticalSection(&dl->lock);
    return dl;
}

void tirava_downloader_destroy(tirava_downloader_t *dl) {
    if (!dl) return;
    tirava_downloader_cancel(dl);
    if (dl->thread) {
        WaitForSingleObject(dl->thread, INFINITE);
        CloseHandle(dl->thread);
        dl->thread = NULL;
    }
    close_active_request(dl);
    DeleteCriticalSection(&dl->lock);
    free(dl);
}

bool tirava_downloader_is_busy(const tirava_downloader_t *dl) {
    if (!dl) return false;
    return InterlockedCompareExchange((volatile LONG *)&dl->busy, 0, 0) != 0;
}

void tirava_downloader_cancel(tirava_downloader_t *dl) {
    if (!dl) return;
    InterlockedExchange(&dl->cancel_req, 1);
    close_active_request(dl);
}

void tirava_downloader_status(tirava_downloader_t *dl, tirava_dl_status_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    if (!dl) return;
    EnterCriticalSection(&dl->lock);
    *out = dl->status;
    LeaveCriticalSection(&dl->lock);
}

bool tirava_downloader_start(tirava_downloader_t *dl, const char *models_dir,
                          const tirava_model_entry_t *entry, bool also_fetch_vad,
                          char *err, size_t err_len) {
    if (err && err_len > 0) err[0] = '\0';
    if (!dl || !models_dir || !models_dir[0] || !entry || !entry->id || !entry->id[0] ||
        !entry->filename || !entry->filename[0]) {
        if (err && err_len > 0) snprintf(err, err_len, "Invalid download arguments.");
        return false;
    }
    if (InterlockedCompareExchange(&dl->busy, 1, 0) != 0) {
        if (err && err_len > 0) snprintf(err, err_len, "Another download is already in progress.");
        return false;
    }
    if (dl->thread) {
        WaitForSingleObject(dl->thread, INFINITE);
        CloseHandle(dl->thread);
        dl->thread = NULL;
    }

    memset(&dl->active_job, 0, sizeof dl->active_job);
    snprintf(dl->active_job.models_dir, sizeof dl->active_job.models_dir, "%s", models_dir);
    snprintf(dl->active_job.id, sizeof dl->active_job.id, "%s", entry->id);
    snprintf(dl->active_job.filename, sizeof dl->active_job.filename, "%s", entry->filename);
    dl->active_job.also_fetch_vad = also_fetch_vad;

    EnterCriticalSection(&dl->lock);
    dl->status.stage = TIRAVA_DL_DOWNLOADING;
    snprintf(dl->status.id, sizeof dl->status.id, "%s", entry->id);
    snprintf(dl->status.filename, sizeof dl->status.filename, "%s", entry->filename);
    snprintf(dl->status.dest_path, sizeof dl->status.dest_path, "%s\\%s", models_dir, entry->filename);
    dl->status.bytes_done = 0;
    dl->status.bytes_total = 0;
    dl->status.progress = 0.0f;
    dl->status.error[0] = '\0';
    LeaveCriticalSection(&dl->lock);

    InterlockedExchange(&dl->cancel_req, 0);

    uintptr_t th = _beginthreadex(NULL, 0, dl_thread_proc, dl, 0, NULL);
    if (th == 0) {
        EnterCriticalSection(&dl->lock);
        dl->status.stage = TIRAVA_DL_IDLE;
        LeaveCriticalSection(&dl->lock);
        InterlockedExchange(&dl->busy, 0);
        if (err && err_len > 0) snprintf(err, err_len, "Failed to start download thread.");
        return false;
    }
    dl->thread = (HANDLE)th;
    notify_ui(dl);
    return true;
}
