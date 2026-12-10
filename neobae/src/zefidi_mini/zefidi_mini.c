/*
 * © 2021–2026 zefie
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * zefidi mini: a compact NeoBAE player for small (640x480) screens.
 *
 * Pure Win32 + GDI, ANSI APIs only, so it runs on Windows 95/98/ME as well as
 * NT and later. No SDL, no common-controls requirement. The whole window is
 * custom drawn into one back buffer; controls are rectangles hit-tested by id.
 *
 * Layout (400 px wide, stacked like a classic skinned player):
 *   title bar      14 px   menu, minimize, shade, close
 *   main panel    136 px   LCD (time, visualizer, song info), seek, transport,
 *                          volume, toggles
 *   FX panel      104 px   16 channel mute/solo + VU, tempo, transpose,
 *                          reverb, engine mode, chorus/LFO, karaoke, embedded
 *                          banks                                   (toggle)
 *   playlist      150 px   list + add/remove/load/save                (toggle)
 * Everything open is 404 px tall; window shade collapses it to the title bar.
 */

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mmsystem.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "X_API.h"
#include "BAE_API.h"
#include "NeoBAE.h"
#include "GenSnd.h"
#if USE_RMI_SUPPORT == TRUE
#include "GenRMI.h"
#endif
#if USE_SF2_SUPPORT == TRUE && _USING_FLUIDLITE == TRUE
#include "GenSF2_FluidLite.h"
#endif
#if USE_NATIVE_DLS == TRUE
#include "GenDLS_MobileBAE.h"
#endif

#ifndef WM_MOUSEWHEEL
#define WM_MOUSEWHEEL 0x020A
#endif
#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)
#endif
#ifndef OPENFILENAME_SIZE_VERSION_400A
#define OPENFILENAME_SIZE_VERSION_400A CDSIZEOF_STRUCT(OPENFILENAMEA, lpTemplateName)
#endif

#define APP_NAME "zefidi mini"
#define APP_CLASS "ZefidiMiniWnd"
#define BUILTIN_BANK "__builtin__"

/* ------------------------------------------------------------------------- */
/* Layout                                                                    */
/* ------------------------------------------------------------------------- */

#define WIN_W 400
#define TITLE_H 14
#define MAIN_H 150
#define FX_H 104
#define PL_H 150
#define PL_ROWS 10
#define PL_ROW_H 12
#define LCD_X 6
#define LCD_Y 18
#define LCD_W 388
#define LCD_H 72
#define TIMER_MS 40

/* Control ids (hit-test targets). */
enum
{
    C_NONE = 0,
    C_MENU, C_MIN, C_SHADE, C_CLOSE,
    C_TIME, C_VIS, C_INFO,
    C_SEEK,
    C_PREV, C_PLAY, C_PAUSE, C_STOP, C_NEXT, C_OPEN,
    C_VOL,
    C_SHUF, C_REP, C_BANK, C_EXPORT, C_FX, C_PL,
    C_CH0,
    C_CH15 = C_CH0 + 15,
    C_TEMPO,
    C_KEY_DN, C_KEY_UP, C_KEY_VAL,
    C_REV_PREV, C_REV_NAME, C_REV_NEXT,
    C_MODE_PREV, C_MODE_NAME, C_MODE_NEXT,
    C_CHORUS, C_LFO, C_KARAOKE, C_EMBED,
    C_PL_LIST, C_PL_SCROLL,
    C_PL_ADD, C_PL_ADDDIR, C_PL_REM, C_PL_CLR, C_PL_LOAD, C_PL_SAVE,
    C_COUNT
};

/* Menu command ids. */
enum
{
    IDM_OPEN = 100, IDM_OPEN_DIR, IDM_ADD_FILES, IDM_ADD_DIR,
    IDM_BANK_LOAD, IDM_BANK_BUILTIN, IDM_BANK_DEFAULT,
    IDM_EXPORT,
    IDM_PLAY, IDM_PAUSE, IDM_STOP, IDM_PREV, IDM_NEXT, IDM_BACK5, IDM_FWD5,
    IDM_REPEAT_OFF, IDM_REPEAT_ALL, IDM_REPEAT_ONE, IDM_SHUFFLE,
    IDM_VIEW_FX, IDM_VIEW_PL, IDM_VIEW_SHADE, IDM_VIEW_ONTOP, IDM_VIEW_REMAIN,
    IDM_VIS_CH, IDM_VIS_SCOPE, IDM_VIS_OFF,
    IDM_STEREO, IDM_CHORUS, IDM_LFO, IDM_EMBED, IDM_KARAOKE,
    IDM_CH_ALL_ON, IDM_CH_ALL_OFF, IDM_RESET_FX,
    IDM_PL_LOAD, IDM_PL_SAVE, IDM_PL_CLEAR, IDM_PL_SORT, IDM_PL_REMOVE,
    IDM_ABOUT, IDM_EXIT,
    IDM_RATE_BASE = 300,
    IDM_TERP_BASE = 320,
    IDM_VOICES_BASE = 330,
    IDM_CURVE_BASE = 340,
    IDM_MODE_BASE = 350,
    IDM_DEVICE_BASE = 360,
    IDM_REVERB_BASE = 400,
    IDM_MAXV_BASE = 450
};

enum { REPEAT_OFF = 0, REPEAT_ALL = 1, REPEAT_ONE = 2 };
enum { VIS_CHANNELS = 0, VIS_SCOPE = 1, VIS_OFF = 2 };

static const int kRates[] = {8000, 11025, 16000, 22050, 32000, 44100, 48000};
static const char *const kTerpNames[] = {"Drop Sample", "2-Point", "Linear", "Sinc"};
static const int kVoices[] = {16, 24, 32, 48, 64, 96};
/* Max Voices: MIDI voice cap of the emulated device (WebTV / Nokia S40), as in zefidi. */
static const int kMaxVoices[] = {4, 8, 12, 16, 20, 24, 32, 48, 64};
static const char *const kCurveNames[] = {"NeoBAE S Curve", "Peaky S Curve", "WebTV Curve",
                                          "2x Exponential", "2x Linear", "No Curve"};
static const char *const kModeNames[] = {"Standard", "WebTV", "Nokia S40"};
static const char *const kReverbNames[] = {
    "None", "Igor's Closet", "Igor's Garage", "Igor's Acoustic Lab", "Igor's Cavern",
    "Igor's Dungeon", "Small Reflections", "Early Reflections", "Basement",
    "Banquet Hall", "Catacombs",
#if USE_NEO_EFFECTS == TRUE
    "Neo Room", "Neo Hall", "Neo Cavern", "Neo Dungeon", "Neo Nokia", "MobileBAE",
    "Neo Tap Delay",
#endif
};
#define REVERB_COUNT ((int)(sizeof(kReverbNames) / sizeof(kReverbNames[0])))
#define COUNTOF(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ------------------------------------------------------------------------- */
/* Settings (INI next to the EXE)                                            */
/* ------------------------------------------------------------------------- */

typedef struct
{
    int volume;       /* 0..100 */
    int repeat;       /* REPEAT_* */
    int shuffle;
    int reverb;       /* BAEReverbType, 1..REVERB_COUNT */
    int tempo;        /* percent, 25..200 */
    int transpose;    /* semitones, -24..24 */
    int rate;         /* Hz */
    int terp;         /* BAETerpMode */
    int stereo;
    int voices;
    int curve;        /* 0..5 */
    int mode;         /* BAEEngineMode */
    int mode_poly;    /* engine mode voice cap; 0 = mode default */
    int device;       /* -1 = backend default */
    int chorus;       /* classic chorus */
    int lfo;          /* classic LFO */
    int embedded;     /* use RMI/XMF embedded banks */
    int karaoke;
    int show_fx;
    int show_pl;
    int shade;
    int on_top;
    int remaining;
    int vis;
    int win_x, win_y;
    char bank[MAX_PATH]; /* "" = default search, BUILTIN_BANK, or a path */
    char last_dir[MAX_PATH];
} Settings;

static Settings S;
static char g_ini_path[MAX_PATH];
static char g_m3u_path[MAX_PATH];
static char g_exe_dir[MAX_PATH];

/* ------------------------------------------------------------------------- */
/* Playlist                                                                  */
/* ------------------------------------------------------------------------- */

typedef struct
{
    char *path;
    char *title;
    int len_ms; /* -1 until the track has been loaded once */
} PLEntry;

static PLEntry *g_pl;
static int g_pl_count, g_pl_cap;
static int g_pl_cur = -1;  /* playing entry */
static int g_pl_sel = -1;  /* selected entry */
static int g_pl_top = 0;   /* first visible row */
static int g_hist[64];     /* shuffle history for Prev */
static int g_hist_len;

/* ------------------------------------------------------------------------- */
/* Engine state                                                              */
/* ------------------------------------------------------------------------- */

static BAEMixer g_mixer;
static BAESong g_song;
static BAESound g_sound;
static BOOL g_loaded, g_is_audio, g_playing, g_paused;
static BOOL g_audio_ok;
static char g_cur_path[MAX_PATH];
static char g_cur_title[256];
static char g_cur_kind[12];
static int g_len_ms;
static int g_pending_ms; /* start position while stopped */
static DWORD g_start_tick;
static char g_bank_name[160];
static BOOL g_embedded_active;
static BOOL g_ch_on[16];
static double g_sound_gain = 1.0;
static int g_eff_rate, g_eff_terp, g_eff_curve;
static volatile BOOL g_exporting;
static volatile BOOL g_export_cancel;
static int g_export_pct;

/* Karaoke text (written by the engine's lyric callback on the audio thread). */
static CRITICAL_SECTION g_lyr_cs;
static char g_lyr_line[160];
static char g_lyr_prev[160];

/* ------------------------------------------------------------------------- */
/* UI state                                                                  */
/* ------------------------------------------------------------------------- */

static HINSTANCE g_inst;
static HWND g_hwnd;
static HDC g_mem;
static HBITMAP g_bmp, g_bmp_old;
static int g_bw, g_bh;
static HFONT g_font, g_font_small;
static RECT g_rc[C_COUNT];
static BOOL g_rc_on[C_COUNT];
static int g_win_h;
static int g_pressed;      /* control id held by the mouse */
static BOOL g_press_in;    /* pointer still inside it */
static int g_drag_ms = -1; /* seek drag preview */
static int g_drag_row = -1;
static BOOL g_list_focus;
static int g_scroll_grab;  /* thumb offset while dragging the list scrollbar */
static char g_status[160];
static DWORD g_status_until;
static int g_marquee_x;
static DWORD g_marquee_pause;
static float g_vu[16], g_vu_peak[16];
static float g_out_l, g_out_r;
static int16_t g_scope_l[16384], g_scope_r[16384];
static int g_scope_n;

/* Palette */
#define COL_BG RGB(44, 44, 58)
#define COL_BG2 RGB(32, 32, 44)
#define COL_HI RGB(104, 104, 128)
#define COL_LO RGB(12, 12, 18)
#define COL_BTN RGB(70, 70, 90)
#define COL_BTN_DN RGB(52, 52, 68)
#define COL_TXT RGB(220, 220, 230)
#define COL_TXT_DIM RGB(140, 140, 160)
#define COL_TITLE RGB(26, 34, 92)
#define COL_TITLE2 RGB(44, 58, 140)
#define COL_LCD RGB(0, 0, 0)
#define COL_LCD_ON RGB(0, 232, 64)
#define COL_LCD_MID RGB(0, 160, 44)
#define COL_LCD_DIM RGB(0, 48, 16)
#define COL_LED_ON RGB(0, 255, 90)
#define COL_LED_OFF RGB(20, 60, 30)
#define COL_ACCENT RGB(255, 176, 32)
#define COL_RED RGB(230, 60, 50)
#define COL_YEL RGB(240, 220, 40)
#define COL_SEL RGB(30, 50, 130)

static void ui_relayout(void);
static void ui_invalidate(void);
static void set_status(const char *fmt, ...);
static BOOL play_index(int idx);
static void cmd(int id);

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = (char *)malloc(n);
    if (d)
        memcpy(d, s, n);
    return d;
}

static void xstrcpy(char *dst, const char *src, size_t size)
{
    if (!size)
        return;
    strncpy(dst, src ? src : "", size - 1);
    dst[size - 1] = '\0';
}

static const char *path_base(const char *p)
{
    const char *b = p;
    for (; *p; ++p)
        if (*p == '\\' || *p == '/' || *p == ':')
            b = p + 1;
    return b;
}

static const char *path_ext(const char *p)
{
    const char *b = path_base(p);
    const char *dot = strrchr(b, '.');
    return dot ? dot + 1 : "";
}

static void path_dir(const char *p, char *out, size_t size)
{
    const char *b = path_base(p);
    size_t n = (size_t)(b - p);
    if (n >= size)
        n = size - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

static void title_from_path(const char *p, char *out, size_t size)
{
    char *dot;
    xstrcpy(out, path_base(p), size);
    dot = strrchr(out, '.');
    if (dot && dot != out)
        *dot = '\0';
}

static void fmt_time(char *out, size_t size, int ms)
{
    int s;
    if (ms < 0)
    {
        xstrcpy(out, "-:--", size);
        return;
    }
    s = ms / 1000;
    snprintf(out, size, "%d:%02d", s / 60, s % 60);
}

static int clampi(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static BOOL file_exists(const char *p)
{
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static BOOL dir_exists(const char *p)
{
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void set_status(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_status, sizeof(g_status), fmt, ap);
    va_end(ap);
    g_status_until = GetTickCount() + 3000;
    ui_invalidate();
}

static void errorbox(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    MessageBoxA(g_hwnd, buf, APP_NAME, MB_OK | MB_ICONWARNING);
}

/* Extensions offered by Open and picked up when adding folders. Files are
 * still identified by content when loaded, so this only filters listings. */
static const char *const kExts[] = {
    "mid", "midi", "kar", "smf", "rmi", "rmf",
#if USE_XMF_SUPPORT == TRUE
    "xmf", "mxmf",
#endif
#if USE_ZMF_SUPPORT == TRUE
    "zmf",
#endif
#if USE_RETRO_RINGTONE_SUPPORT == TRUE
    "imy", "emy", "rng", "rtx", "rtttl", "txt",
#endif
    "wav", "aif", "aiff", "au",
#if USE_MPEG_DECODER == TRUE
    "mp2", "mp3",
#endif
#if USE_FLAC_DECODER == TRUE
    "flac",
#endif
#if USE_VORBIS_DECODER == TRUE
    "ogg", "oga",
#endif
#if USE_OPUS_DECODER == TRUE
    "opus",
#endif
#if USE_ADP_SUPPORT == TRUE
    "adp",
#endif
#if USE_ADX_SUPPORT == TRUE
    "adx",
#endif
#if USE_QOA_SUPPORT == TRUE
    "qoa",
#endif
#if USE_WMA_SUPPORT == TRUE
    "wma",
#endif
};

static BOOL ext_supported(const char *path)
{
    const char *e = path_ext(path);
    int i;
    /* .txt is only a ringtone container inside folders full of documents:
     * accept it when opened explicitly, but not when scanning folders. */
    if (_stricmp(e, "txt") == 0)
        return FALSE;
    for (i = 0; i < COUNTOF(kExts); ++i)
        if (_stricmp(e, kExts[i]) == 0)
            return TRUE;
    return FALSE;
}

static BOOL ext_is_playlist(const char *path)
{
    const char *e = path_ext(path);
    return _stricmp(e, "m3u") == 0 || _stricmp(e, "pls") == 0;
}

/* ------------------------------------------------------------------------- */
/* Settings                                                                  */
/* ------------------------------------------------------------------------- */

static int ini_int(const char *key, int def)
{
    return (int)GetPrivateProfileIntA("zefidi_mini", key, def, g_ini_path);
}

static void ini_put(const char *key, int v)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", v);
    WritePrivateProfileStringA("zefidi_mini", key, buf, g_ini_path);
}

static void settings_load(void)
{
    S.volume = clampi(ini_int("volume", 80), 0, 100);
    S.repeat = clampi(ini_int("repeat", REPEAT_OFF), 0, 2);
    S.shuffle = ini_int("shuffle", 0) != 0;
    S.reverb = clampi(ini_int("reverb", BAE_REVERB_TYPE_8), 1, REVERB_COUNT);
    S.tempo = clampi(ini_int("tempo", 100), 25, 200);
    S.transpose = clampi(ini_int("transpose", 0), -24, 24);
    S.rate = ini_int("rate", 44100);
    S.terp = clampi(ini_int("terp", BAE_LINEAR_INTERPOLATION), 0, 3);
    S.stereo = ini_int("stereo", 1) != 0;
    S.voices = clampi(ini_int("voices", 64), 8, 96);
    S.curve = clampi(ini_int("curve", 1), 0, 5);
    S.mode = clampi(ini_int("mode", 0), 0, 2);
    S.mode_poly = clampi(ini_int("mode_polyphony", 0), 0, 64);
    S.device = ini_int("device", -1);
    S.chorus = ini_int("classic_chorus", 0) != 0;
    S.lfo = ini_int("classic_lfo", 0) != 0;
    S.embedded = ini_int("embedded_banks", 1) != 0;
    S.karaoke = ini_int("karaoke", 1) != 0;
    S.show_fx = ini_int("show_fx", 1) != 0;
    S.show_pl = ini_int("show_playlist", 1) != 0;
    S.shade = ini_int("shade", 0) != 0;
    S.on_top = ini_int("on_top", 0) != 0;
    S.remaining = ini_int("time_remaining", 0) != 0;
    S.vis = clampi(ini_int("visualizer", VIS_CHANNELS), 0, 2);
    S.win_x = ini_int("x", CW_USEDEFAULT);
    S.win_y = ini_int("y", CW_USEDEFAULT);
    GetPrivateProfileStringA("zefidi_mini", "bank", "", S.bank, sizeof(S.bank), g_ini_path);
    GetPrivateProfileStringA("zefidi_mini", "last_dir", "", S.last_dir, sizeof(S.last_dir), g_ini_path);

    {
        int i, ok = 0;
        for (i = 0; i < COUNTOF(kRates); ++i)
            if (kRates[i] == S.rate)
                ok = 1;
        if (!ok)
            S.rate = 44100;
    }
    if (S.mode != BAE_ENGINE_MODE_STANDARD && !BAE_IsEngineModeAvailable((BAEEngineMode)S.mode))
        S.mode = BAE_ENGINE_MODE_STANDARD;
}

static void settings_save(void)
{
    ini_put("volume", S.volume);
    ini_put("repeat", S.repeat);
    ini_put("shuffle", S.shuffle);
    ini_put("reverb", S.reverb);
    ini_put("tempo", S.tempo);
    ini_put("transpose", S.transpose);
    ini_put("rate", S.rate);
    ini_put("terp", S.terp);
    ini_put("stereo", S.stereo);
    ini_put("voices", S.voices);
    ini_put("curve", S.curve);
    ini_put("mode", S.mode);
    ini_put("mode_polyphony", S.mode_poly);
    ini_put("device", S.device);
    ini_put("classic_chorus", S.chorus);
    ini_put("classic_lfo", S.lfo);
    ini_put("embedded_banks", S.embedded);
    ini_put("karaoke", S.karaoke);
    ini_put("show_fx", S.show_fx);
    ini_put("show_playlist", S.show_pl);
    ini_put("shade", S.shade);
    ini_put("on_top", S.on_top);
    ini_put("time_remaining", S.remaining);
    ini_put("visualizer", S.vis);
    ini_put("x", S.win_x);
    ini_put("y", S.win_y);
    WritePrivateProfileStringA("zefidi_mini", "bank", S.bank, g_ini_path);
    WritePrivateProfileStringA("zefidi_mini", "last_dir", S.last_dir, g_ini_path);
}

/* ------------------------------------------------------------------------- */
/* Engine                                                                    */
/* ------------------------------------------------------------------------- */

static void audio_task(void *ref)
{
    if (!g_exporting && ref)
        BAEMixer_ServiceStreams((BAEMixer)ref);
}

/* Output settings in effect. Engine modes no longer lock these: picking a
 * mode switches to its defaults (set_mode) and the user may change them. */
static void eng_compute_effective(void)
{
    g_eff_rate = S.rate;
    g_eff_terp = S.terp;
    g_eff_curve = S.curve;
}

static void eng_apply_volume(void)
{
    double norm = (double)S.volume / 100.0;
    double gain = norm * norm;

    if (!g_mixer)
        return;
    if (g_is_audio && g_sound)
    {
        /* Same mapping zefidi uses so PCM files sit level with MIDI. */
        double mult = 3.0 * (1.0 + (double)S.volume / 100.0);
        g_sound_gain = gain * mult * 0.25;
        BAESound_SetVolume(g_sound, FLOAT_TO_UNSIGNED_FIXED(g_sound_gain));
        BAEMixer_SetOutputGain(g_mixer, 100);
    }
    else
    {
        if (g_song)
            BAESong_SetVolume(g_song, FLOAT_TO_UNSIGNED_FIXED(1.0));
        BAEMixer_SetOutputGain(g_mixer, (int32_t)(gain * 100.0 + 0.5));
    }
    BAEMixer_SetGlobalVolume(g_mixer, FLOAT_TO_UNSIGNED_FIXED(1.0));
}

static void eng_apply_reverb(void)
{
    if (g_mixer)
        BAEMixer_SetDefaultReverb(g_mixer, (BAEReverbType)S.reverb);
}

static void eng_apply_mutes(void)
{
    int i;
    if (!g_song || g_is_audio)
        return;
    for (i = 0; i < 16; ++i)
    {
        if (g_ch_on[i])
            BAESong_UnmuteChannel(g_song, (uint16_t)i);
        else
            BAESong_MuteChannel(g_song, (uint16_t)i);
    }
}

static void eng_refresh_length(void)
{
    if (g_is_audio && g_sound)
    {
        BAESampleInfo info;
        if (BAESound_GetInfo(g_sound, &info) == BAE_NO_ERROR)
        {
            double sr = (double)(info.sampledRate >> 16) + (double)(info.sampledRate & 0xFFFF) / 65536.0;
            g_len_ms = sr > 0 ? (int)((double)info.waveFrames * 1000.0 / sr) : 0;
        }
    }
    else if (g_song)
    {
        uint32_t us = 0;
        if (BAESong_GetMicrosecondLength(g_song, &us) == BAE_NO_ERROR)
            g_len_ms = (int)(us / 1000UL);
    }
}

static void eng_apply_tempo(void)
{
    if (!g_song || g_is_audio)
        return;
    BAESong_SetMasterTempo(g_song, FLOAT_TO_UNSIGNED_FIXED((double)S.tempo / 100.0));
    eng_refresh_length();
}

static void eng_apply_transpose(void)
{
    if (g_song && !g_is_audio)
        BAESong_SetTranspose(g_song, S.transpose);
}

static void eng_apply_loops(void)
{
    if (g_is_audio && g_sound)
        BAESound_SetLoopCount(g_sound, S.repeat == REPEAT_ONE ? 0xFFFFFFFFUL : 0);
    else if (g_song)
        BAESong_SetLoops(g_song, S.repeat == REPEAT_ONE ? 32767 : 0);
}

static void bank_name_from(const BAEBankLoadInfo *info, const char *path)
{
    char buf[160];
    buf[0] = '\0';
    if (info->kind == BAE_BANK_KIND_BUILTIN)
    {
        xstrcpy(g_bank_name, "Built-in", sizeof(g_bank_name));
        if (info->token && BAE_GetBankFriendlyName(g_mixer, info->token, buf, sizeof(buf)) == BAE_NO_ERROR && buf[0])
            snprintf(g_bank_name, sizeof(g_bank_name), "Built-in: %s", buf);
        return;
    }
    if (info->token && BAE_GetBankFriendlyName(g_mixer, info->token, buf, sizeof(buf)) == BAE_NO_ERROR && buf[0])
    {
        xstrcpy(g_bank_name, buf, sizeof(g_bank_name));
        return;
    }
    title_from_path(path, buf, sizeof(buf));
    snprintf(g_bank_name, sizeof(g_bank_name), "%s (%s)", buf,
             info->kind == BAE_BANK_KIND_SF2 ? "SF2" : info->kind == BAE_BANK_KIND_DLS ? "DLS" : "HSB");
}

static BOOL eng_try_bank(const char *path)
{
    BAEBankLoadInfo info;
    memset(&info, 0, sizeof(info));
    if (!file_exists(path))
        return FALSE;
    if (BAEMixer_LoadBankFromPath(g_mixer, (BAEPathName)path, &info) != BAE_NO_ERROR)
        return FALSE;
    bank_name_from(&info, path);
    return TRUE;
}

/* Load the bank chosen in S.bank: a file, the built-in bank, or (empty) the
 * first patches.* found next to the EXE, falling back to the built-in. */
static BOOL eng_load_bank(void)
{
    static const char *const names[] = {"patches.hsb", "patches.zsb",
#if USE_NATIVE_DLS == TRUE
                                        "patches.dls",
#endif
#if USE_SF2_SUPPORT == TRUE
                                        "patches.sf2",
#endif
    };
    char p[MAX_PATH];
    int i;

    if (!g_mixer)
        return FALSE;
    g_bank_name[0] = '\0';

    if (S.bank[0] && strcmp(S.bank, BUILTIN_BANK) != 0)
    {
        if (eng_try_bank(S.bank))
            return TRUE;
        set_status("Bank not loaded: %s", path_base(S.bank));
    }
    else if (!S.bank[0])
    {
        for (i = 0; i < COUNTOF(names); ++i)
        {
            snprintf(p, sizeof(p), "%s%s", g_exe_dir, names[i]);
            if (eng_try_bank(p))
                return TRUE;
        }
    }
#if _BUILT_IN_PATCHES == TRUE
    {
        BAEBankLoadInfo info;
        memset(&info, 0, sizeof(info));
        if (BAEMixer_LoadBankBuiltinOnly(g_mixer, &info) == BAE_NO_ERROR)
        {
            info.kind = BAE_BANK_KIND_BUILTIN;
            bank_name_from(&info, "");
            return TRUE;
        }
    }
#endif
    xstrcpy(g_bank_name, "(no bank)", sizeof(g_bank_name));
    return FALSE;
}

static void lyric_reset(void)
{
    EnterCriticalSection(&g_lyr_cs);
    g_lyr_line[0] = '\0';
    g_lyr_prev[0] = '\0';
    LeaveCriticalSection(&g_lyr_cs);
}

#if SUPPORT_KARAOKE == TRUE
static void lyric_newline_locked(void)
{
    if (g_lyr_line[0])
    {
        xstrcpy(g_lyr_prev, g_lyr_line, sizeof(g_lyr_prev));
        g_lyr_line[0] = '\0';
    }
}

/* Audio thread. '/' and '\' start a new line (KAR convention); '@' lines are
 * KAR header tags, not lyrics. */
static void lyric_callback(struct GM_Song *song, const char *text, uint32_t t_us, void *ref)
{
    size_t len;
    (void)song;
    (void)t_us;
    (void)ref;
    if (!text)
        return;
    EnterCriticalSection(&g_lyr_cs);
    if (!text[0])
        lyric_newline_locked();
    else if (text[0] != '@')
    {
        for (; *text; ++text)
        {
            unsigned char ch = (unsigned char)*text;
            if (ch == '/' || ch == '\\' || ch == '\r' || ch == '\n')
            {
                lyric_newline_locked();
                continue;
            }
            if (ch < 32)
                continue;
            len = strlen(g_lyr_line);
            if (len + 1 >= sizeof(g_lyr_line))
            {
                /* Overlong line: keep the newest text visible. */
                memmove(g_lyr_line, g_lyr_line + 40, len - 40 + 1);
                len -= 40;
            }
            g_lyr_line[len] = (char)ch;
            g_lyr_line[len + 1] = '\0';
        }
    }
    LeaveCriticalSection(&g_lyr_cs);
}
#endif

/* Leave a song that brought its own bank (RMI/XMF): drop the embedded bank
 * and reload the user's. Mirrors zefidi's bae_load_song. */
static void eng_restore_user_bank(void)
{
    if (!g_embedded_active)
        return;
#if USE_RMI_SUPPORT == TRUE
    GM_ClearRMISoundbankFlag();
#endif
#if USE_SF2_SUPPORT == TRUE && _USING_FLUIDLITE == TRUE
    GM_UnloadSF2Soundfont();
    GM_SetMixerSF2Mode(FALSE);
#endif
#if USE_NATIVE_DLS == TRUE
    BAEMixer_UnloadXMFDLSOverlayBank(g_mixer);
    BAEMixer_UnloadDLSBank(g_mixer);
    GM_SetMixerDLSMode(FALSE);
#endif
    g_embedded_active = FALSE;
    eng_load_bank();
}

static void eng_unload(void)
{
    if (g_song)
    {
        BAESong_Stop(g_song, FALSE);
#if SUPPORT_KARAOKE == TRUE
        BAESong_SetLyricCallback(g_song, NULL, NULL);
#endif
        BAESong_Delete(g_song);
        g_song = NULL;
    }
    if (g_sound)
    {
        BAESound_Stop(g_sound, FALSE);
        BAESound_Delete(g_sound);
        g_sound = NULL;
    }
    g_loaded = g_is_audio = g_playing = g_paused = FALSE;
    g_len_ms = 0;
    g_pending_ms = 0;
    g_cur_kind[0] = '\0';
    lyric_reset();
    eng_restore_user_bank();
}

static const char *kind_name(BAEFileType t)
{
    switch (t)
    {
    case BAE_MIDI_TYPE: return "MIDI";
    case BAE_RMF: return "RMF";
#if USE_RMI_SUPPORT == TRUE
    case BAE_RMI: return "RMI";
#endif
#if USE_XMF_SUPPORT == TRUE
    case BAE_XMF: return "XMF";
#endif
    case BAE_WAVE_TYPE: return "WAV";
    case BAE_AIFF_TYPE: return "AIFF";
    case BAE_AU_TYPE: return "AU";
#if USE_MPEG_DECODER == TRUE
    case BAE_MPEG_TYPE: return "MPEG";
#endif
#if USE_FLAC_DECODER == TRUE
    case BAE_FLAC_TYPE: return "FLAC";
#endif
#if USE_VORBIS_DECODER == TRUE
    case BAE_VORBIS_TYPE: return "OGG";
#endif
#if USE_OPUS_DECODER == TRUE
    case BAE_OPUS_TYPE: return "OPUS";
#endif
#if USE_RETRO_RINGTONE_SUPPORT == TRUE
    case BAE_RINGTONE_IMY:
    case BAE_RINGTONE_RNG:
    case BAE_RINGTONE_RTX: return "TONE";
#endif
    default: return "FILE";
    }
}

static BOOL type_is_audio(BAEFileType t)
{
    return t == BAE_WAVE_TYPE || t == BAE_AIFF_TYPE || t == BAE_AU_TYPE
#if USE_MPEG_DECODER == TRUE
           || t == BAE_MPEG_TYPE
#endif
#if USE_FLAC_DECODER == TRUE
           || t == BAE_FLAC_TYPE
#endif
#if USE_VORBIS_DECODER == TRUE
           || t == BAE_VORBIS_TYPE
#endif
#if USE_OPUS_DECODER == TRUE
           || t == BAE_OPUS_TYPE
#endif
#if USE_ADP_SUPPORT == TRUE
           || t == BAE_ADP_TYPE
#endif
#if USE_ADX_SUPPORT == TRUE
           || t == BAE_ADX_TYPE
#endif
#if USE_QOA_SUPPORT == TRUE
           || t == BAE_QOA_TYPE
#endif
#if USE_WMA_SUPPORT == TRUE
           || t == BAE_WMA_TYPE
#endif
        ;
}

/* RMF and ZMF share BAE_RMF; tell them apart from the container header
 * (map ID 'IREZ'/'ZREZ' + big-endian version), as zefidi's info dialog does:
 * version 2 and up is ZMF. Shows e.g. "ZMFv2"; plain RMF stays "RMF". */
static void rmf_container_kind(const char *path, char *out, size_t n)
{
    unsigned char h[8];
    unsigned long ver;
    FILE *f = fopen(path, "rb");

    if (!f)
        return;
    if (fread(h, 1, sizeof(h), f) != sizeof(h))
    {
        fclose(f);
        return;
    }
    fclose(f);
    if ((memcmp(h, "IREZ", 4) && memcmp(h, "ZREZ", 4)))
        return;
    ver = ((unsigned long)h[4] << 24) | ((unsigned long)h[5] << 16) |
          ((unsigned long)h[6] << 8) | (unsigned long)h[7];
    if (ver >= 2)
        _snprintf(out, n, "ZMFv%lu", ver);
    else if (!memcmp(h, "ZREZ", 4))
        xstrcpy(out, "ZMF", n);
    out[n - 1] = '\0';
}

static BOOL eng_load(const char *path)
{
    BAEFileType ft;
    BAEResult r = BAE_NO_ERROR;

    if (!g_mixer)
        return FALSE;
    eng_unload();

    ft = X_DetermineFileType(path);
    if (ft == BAE_INVALID_TYPE)
        return FALSE;
    xstrcpy(g_cur_kind, kind_name(ft), sizeof(g_cur_kind));
    if (ft == BAE_RMF)
        rmf_container_kind(path, g_cur_kind, sizeof(g_cur_kind));

#if USE_SF2_SUPPORT == TRUE
    GM_ResetSF2();
#endif

    if (type_is_audio(ft))
    {
        g_sound = BAESound_New(g_mixer);
        if (!g_sound)
            return FALSE;
        r = BAESound_LoadFileSample(g_sound, (BAEPathName)path, ft);
        if (r != BAE_NO_ERROR)
        {
            BAESound_Delete(g_sound);
            g_sound = NULL;
            return FALSE;
        }
        g_is_audio = TRUE;
    }
    else
    {
        g_song = BAESong_New(g_mixer);
        if (!g_song)
            return FALSE;
        if (ft == BAE_RMF)
            r = BAESong_LoadRmfFromFile(g_song, (BAEPathName)path, 0, TRUE);
#if USE_XMF_SUPPORT == TRUE
        else if (ft == BAE_XMF)
            r = BAESong_LoadXmfFromFile(g_song, (BAEPathName)path, TRUE);
#endif
#if USE_RMI_SUPPORT == TRUE
        else if (ft == BAE_RMI)
        {
            r = BAESong_LoadRmiFromFile(g_song, (BAEPathName)path, TRUE, S.embedded ? TRUE : FALSE);
            /* A broken embedded bank: retry with the user's bank, unless the
             * embed is a kind this build cannot play at all. */
            if (r != BAE_NO_ERROR && r != BAE_UNSUPPORTED_HARDWARE && S.embedded)
            {
#if USE_RMI_SUPPORT == TRUE
                GM_ClearRMISoundbankFlag();
#endif
                eng_load_bank();
                r = BAESong_LoadRmiFromFile(g_song, (BAEPathName)path, TRUE, FALSE);
            }
        }
#endif
#if USE_RETRO_RINGTONE_SUPPORT == TRUE
        else if (ft == BAE_RINGTONE_IMY || ft == BAE_RINGTONE_RNG || ft == BAE_RINGTONE_RTX)
        {
            unsigned char *midi = NULL;
            uint32_t size = 0;
            r = BAERingtone_ConvertToMidiFromFile((BAEPathName)path, ft, &midi, &size);
            if (r == BAE_NO_ERROR)
                r = BAESong_LoadMidiFromMemory(g_song, midi, size, TRUE);
            BAERingtone_FreeMidiBuffer(midi);
        }
#endif
        else
            r = BAESong_LoadMidiFromFile(g_song, (BAEPathName)path, TRUE);

        if (r != BAE_NO_ERROR)
        {
            BAESong_Delete(g_song);
            g_song = NULL;
            return FALSE;
        }

        if (S.embedded)
        {
            BOOL rmi = FALSE, xmf = FALSE;
#if USE_RMI_SUPPORT == TRUE
            rmi = GM_LastRMIHadEmbeddedSoundbank() ? TRUE : FALSE;
#endif
#if USE_NATIVE_DLS == TRUE && USE_XMF_SUPPORT == TRUE
            if (!rmi)
                xmf = BAEMixer_HasXMFDLSOverlayBank(g_mixer) != 0;
#endif
            if (rmi || xmf)
            {
                g_embedded_active = TRUE;
                set_status("Using the song's embedded bank");
            }
        }

#if SUPPORT_KARAOKE == TRUE
        if (S.karaoke)
            BAESong_SetLyricCallback(g_song, lyric_callback, NULL);
#endif
    }

    xstrcpy(g_cur_path, path, sizeof(g_cur_path));
    title_from_path(path, g_cur_title, sizeof(g_cur_title));
    if (ft == BAE_RMF)
    {
        char t[128];
        t[0] = '\0';
        if (BAEUtil_GetRmfSongInfoFromFile((BAEPathName)path, 0, TITLE_INFO, t, sizeof(t)) == BAE_NO_ERROR && t[0])
            xstrcpy(g_cur_title, t, sizeof(g_cur_title));
    }

    g_loaded = TRUE;
    eng_apply_reverb();
    eng_apply_tempo();
    eng_apply_transpose();
    eng_apply_mutes();
    eng_apply_loops();
    eng_apply_volume();
    eng_refresh_length();
    g_marquee_x = 0;
    g_marquee_pause = GetTickCount() + 1500;
    return TRUE;
}

static void eng_seek_ms(int ms)
{
    if (!g_loaded)
        return;
    ms = clampi(ms, 0, g_len_ms > 0 ? g_len_ms : 0);
    if (!g_playing)
    {
        g_pending_ms = ms;
        return;
    }
    if (g_is_audio && g_sound)
    {
        BAESampleInfo info;
        if (BAESound_GetInfo(g_sound, &info) == BAE_NO_ERROR)
        {
            double sr = (double)(info.sampledRate >> 16) + (double)(info.sampledRate & 0xFFFF) / 65536.0;
            uint32_t frame = (uint32_t)((double)ms * sr / 1000.0);
            if (frame < info.waveFrames)
                BAESound_SetSamplePlaybackPosition(g_sound, frame);
        }
    }
    else if (g_song)
    {
        uint32_t ticks = 0;
        /* Tick-based so the target stays right after tempo changes. */
        if (BAESong_GetTickLength(g_song, &ticks) == BAE_NO_ERROR && ticks > 0 && g_len_ms > 0)
            BAESong_SetTickPosition(g_song, (uint32_t)((double)ms / (double)g_len_ms * (double)ticks));
        else
            BAESong_SetMicrosecondPosition(g_song, (uint32_t)ms * 1000UL);
        lyric_reset();
    }
}

static int eng_pos_ms(void)
{
    if (!g_loaded)
        return 0;
    if (!g_playing)
        return g_pending_ms;
    if (g_is_audio && g_sound)
    {
        BAESampleInfo info;
        uint32_t pos = 0;
        if (BAESound_GetSamplePlaybackPosition(g_sound, &pos) == BAE_NO_ERROR &&
            BAESound_GetInfo(g_sound, &info) == BAE_NO_ERROR)
        {
            double sr = (double)(info.sampledRate >> 16) + (double)(info.sampledRate & 0xFFFF) / 65536.0;
            if (sr > 0)
                return (int)((double)pos * 1000.0 / sr);
        }
        return 0;
    }
    if (g_song)
    {
        uint32_t cur = 0, total = 0, us = 0;
        if (BAESong_GetTickPosition(g_song, &cur) == BAE_NO_ERROR &&
            BAESong_GetTickLength(g_song, &total) == BAE_NO_ERROR && total > 0 && g_len_ms > 0)
            return (int)((double)cur / (double)total * (double)g_len_ms);
        BAESong_GetMicrosecondPosition(g_song, &us);
        return (int)(us / 1000UL);
    }
    return 0;
}

static BOOL eng_play(void)
{
    if (!g_loaded)
        return FALSE;
    if (g_playing && g_paused)
    {
        if (g_is_audio)
            BAESound_Resume(g_sound);
        else
            BAESong_Resume(g_song);
        g_paused = FALSE;
        return TRUE;
    }
    if (g_playing)
        return TRUE;

    if (g_is_audio)
    {
        uint32_t frame = 0;
        BAESampleInfo info;
        eng_apply_volume();
        eng_apply_loops();
        if (g_pending_ms > 0 && BAESound_GetInfo(g_sound, &info) == BAE_NO_ERROR)
        {
            double sr = (double)(info.sampledRate >> 16) + (double)(info.sampledRate & 0xFFFF) / 65536.0;
            frame = (uint32_t)((double)g_pending_ms * sr / 1000.0);
            if (frame >= info.waveFrames)
                frame = 0;
        }
        if (BAESound_Start(g_sound, 0, FLOAT_TO_UNSIGNED_FIXED(g_sound_gain), frame) != BAE_NO_ERROR)
            return FALSE;
    }
    else
    {
        int start = g_pending_ms;
        eng_apply_loops();
        BAESong_SetMicrosecondPosition(g_song, 0);
        BAESong_Preroll(g_song);
        BAESong_SetVelocityCurve(g_song, g_eff_curve);
        eng_apply_reverb();
        if (BAESong_Start(g_song, 0) != BAE_NO_ERROR)
        {
            BAESong_SetMicrosecondPosition(g_song, 0);
            BAESong_Preroll(g_song);
            if (BAESong_Start(g_song, 0) != BAE_NO_ERROR)
                return FALSE;
        }
        g_playing = TRUE; /* eng_seek_ms only seeks the engine while playing */
        if (start > 0)
            eng_seek_ms(start);
    }
    g_playing = TRUE;
    g_paused = FALSE;
    g_pending_ms = 0;
    g_start_tick = GetTickCount();
    lyric_reset();
    return TRUE;
}

static void eng_pause(void)
{
    if (!g_playing)
        return;
    if (g_paused)
    {
        eng_play();
        return;
    }
    if (g_is_audio)
        BAESound_Pause(g_sound);
    else
        BAESong_Pause(g_song);
    g_paused = TRUE;
}

static void eng_stop(void)
{
    if (g_is_audio && g_sound)
        BAESound_Stop(g_sound, FALSE);
    else if (g_song)
    {
        BAESong_Stop(g_song, FALSE);
        BAESong_AllNotesOff(g_song, 0);
        BAESong_SetMicrosecondPosition(g_song, 0);
    }
    g_playing = g_paused = FALSE;
    g_pending_ms = 0;
    memset(g_vu, 0, sizeof(g_vu));
    memset(g_vu_peak, 0, sizeof(g_vu_peak));
    g_out_l = g_out_r = 0.0f;
    g_scope_n = 0;
    lyric_reset();
}

static BOOL eng_is_done(void)
{
    BAE_BOOL done = FALSE;
    if (!g_playing || g_paused)
        return FALSE;
    if (g_is_audio && g_sound)
        BAESound_IsDone(g_sound, &done);
    else if (g_song)
        BAESong_IsDone(g_song, &done);
    return done ? TRUE : FALSE;
}

static void eng_close(void)
{
    eng_unload();
    if (g_mixer)
    {
        BAEMixer_Close(g_mixer);
        BAEMixer_Delete(g_mixer);
        g_mixer = NULL;
    }
#if USE_SF2_SUPPORT == TRUE && _USING_FLUIDLITE == TRUE
    /* FluidLite keeps its own state alive past the mixer otherwise. */
    GM_CleanupSF2();
#endif
}

/* BAE_SetEngineMode resets the voice cap to the mode default; reapply the
 * user's Max Voices on top (Standard has no cap). */
static void eng_apply_mode(void)
{
    BAE_SetEngineMode((BAEEngineMode)S.mode);
    if (S.mode != BAE_ENGINE_MODE_STANDARD && S.mode_poly > 0)
        BAE_SetEngineModePolyphony((int16_t)S.mode_poly);
}

static int mode_poly_now(void)
{
    if (S.mode == BAE_ENGINE_MODE_STANDARD)
        return 0;
    return S.mode_poly > 0 ? S.mode_poly : BAE_GetEngineModeDefaultPolyphony((BAEEngineMode)S.mode);
}

static BOOL eng_open(void)
{
    BAEWinOSParameters parms;
    BAEAudioModifiers mods = BAE_USE_16;
    int32_t devices = 0;
    BAEResult r;

    eng_compute_effective();
    g_mixer = BAEMixer_New();
    if (!g_mixer)
        return FALSE;

    /* Hand DirectSound our window. Left alone, the backend borrows whatever
     * window is in front, and DirectSound then mutes when that one loses
     * focus. Zero timing values keep the backend defaults. */
    memset(&parms, 0, sizeof(parms));
    parms.windowHandle = (void *)g_hwnd;
    BAEMixer_GetMaxDeviceCount(g_mixer, &devices);
    if (S.device >= devices)
        S.device = -1;
    {
        int32_t dev = S.device;
        if (dev < 0 && BAEMixer_GetCurrentDevice(g_mixer, NULL, &dev) != BAE_NO_ERROR)
            dev = 0;
        BAEMixer_SetCurrentDevice(g_mixer, dev, &parms);
    }

    if (S.stereo)
        mods |= BAE_USE_STEREO;
    r = BAEMixer_Open(g_mixer, (BAERate)g_eff_rate, (BAETerpMode)g_eff_terp, mods,
                      (int16_t)S.voices, 8, 64, TRUE);
    if (r != BAE_NO_ERROR)
    {
        /* Old sound cards may reject the rate: retry at 22 kHz before giving up. */
        r = BAEMixer_Open(g_mixer, BAE_RATE_22K, (BAETerpMode)g_eff_terp, mods,
                          (int16_t)S.voices, 8, 64, TRUE);
        if (r == BAE_NO_ERROR)
            g_eff_rate = 22050;
    }
    if (r != BAE_NO_ERROR)
    {
        BAEMixer_Delete(g_mixer);
        g_mixer = NULL;
        g_audio_ok = FALSE;
        return FALSE;
    }
    g_audio_ok = TRUE;

    BAEMixer_MakeCurrent(g_mixer); /* UI-thread GM_* calls read MusicGlobals */
    BAEMixer_SetAudioTask(g_mixer, audio_task, g_mixer);
    BAE_SetClassicLFO(S.lfo ? TRUE : FALSE);
    BAE_SetClassicChorus(S.chorus ? TRUE : FALSE);
    eng_apply_mode();
    BAE_SetDefaultVelocityCurve(g_eff_curve);
    eng_apply_reverb();
    eng_load_bank();
    eng_apply_volume();
    return TRUE;
}

/* Close and reopen the mixer (rate, interpolation, voices, channels), keeping
 * the current song, position and play state. */
static void eng_reopen(void)
{
    char path[MAX_PATH];
    int pos = eng_pos_ms();
    BOOL had = g_loaded, playing = g_playing && !g_paused;

    xstrcpy(path, g_cur_path, sizeof(path));
    eng_close();
    if (!eng_open())
    {
        errorbox("Could not open the audio device at %d Hz.", g_eff_rate);
        return;
    }
    if (had && eng_load(path))
    {
        g_pending_ms = pos;
        if (playing)
            eng_play();
    }
    ui_invalidate();
}

/* ------------------------------------------------------------------------- */
/* Playlist                                                                  */
/* ------------------------------------------------------------------------- */

static void pl_add(const char *path)
{
    char title[256];
    if (g_pl_count == g_pl_cap)
    {
        int cap = g_pl_cap ? g_pl_cap * 2 : 64;
        PLEntry *n = (PLEntry *)realloc(g_pl, (size_t)cap * sizeof(PLEntry));
        if (!n)
            return;
        g_pl = n;
        g_pl_cap = cap;
    }
    title_from_path(path, title, sizeof(title));
    g_pl[g_pl_count].path = xstrdup(path);
    g_pl[g_pl_count].title = xstrdup(title);
    g_pl[g_pl_count].len_ms = -1;
    if (!g_pl[g_pl_count].path || !g_pl[g_pl_count].title)
    {
        free(g_pl[g_pl_count].path);
        free(g_pl[g_pl_count].title);
        return;
    }
    g_pl_count++;
}

static void pl_remove(int idx)
{
    if (idx < 0 || idx >= g_pl_count)
        return;
    free(g_pl[idx].path);
    free(g_pl[idx].title);
    memmove(&g_pl[idx], &g_pl[idx + 1], (size_t)(g_pl_count - idx - 1) * sizeof(PLEntry));
    g_pl_count--;
    if (g_pl_cur == idx)
        g_pl_cur = -1;
    else if (g_pl_cur > idx)
        g_pl_cur--;
    if (g_pl_sel >= g_pl_count)
        g_pl_sel = g_pl_count - 1;
    g_hist_len = 0;
}

static void pl_clear(void)
{
    while (g_pl_count)
        pl_remove(g_pl_count - 1);
    g_pl_cur = g_pl_sel = -1;
    g_pl_top = 0;
}

static void pl_swap(int a, int b)
{
    PLEntry t;
    if (a < 0 || b < 0 || a >= g_pl_count || b >= g_pl_count || a == b)
        return;
    t = g_pl[a];
    g_pl[a] = g_pl[b];
    g_pl[b] = t;
    if (g_pl_cur == a)
        g_pl_cur = b;
    else if (g_pl_cur == b)
        g_pl_cur = a;
}

static int pl_cmp(const void *a, const void *b)
{
    return _stricmp(((const PLEntry *)a)->title, ((const PLEntry *)b)->title);
}

static void pl_sort(void)
{
    char cur[MAX_PATH];
    int i;
    cur[0] = '\0';
    if (g_pl_cur >= 0)
        xstrcpy(cur, g_pl[g_pl_cur].path, sizeof(cur));
    qsort(g_pl, (size_t)g_pl_count, sizeof(PLEntry), pl_cmp);
    g_pl_cur = -1;
    for (i = 0; cur[0] && i < g_pl_count; ++i)
        if (strcmp(g_pl[i].path, cur) == 0)
            g_pl_cur = i;
    g_hist_len = 0;
}

static void pl_ensure_visible(int idx)
{
    if (idx < 0)
        return;
    if (idx < g_pl_top)
        g_pl_top = idx;
    else if (idx >= g_pl_top + PL_ROWS)
        g_pl_top = idx - PL_ROWS + 1;
    g_pl_top = clampi(g_pl_top, 0, g_pl_count > PL_ROWS ? g_pl_count - PL_ROWS : 0);
}

static void pl_add_dir(const char *dir, int depth)
{
    char pattern[MAX_PATH], full[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    char **names = NULL;
    int n = 0, cap = 0, i;

    if (depth > 8)
        return;
    snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0)
            continue;
        snprintf(full, sizeof(full), "%s\\%s", dir, fd.cFileName);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            pl_add_dir(full, depth + 1);
            continue;
        }
        if (!ext_supported(full))
            continue;
        if (n == cap)
        {
            char **nn;
            cap = cap ? cap * 2 : 32;
            nn = (char **)realloc(names, (size_t)cap * sizeof(char *));
            if (!nn)
                break;
            names = nn;
        }
        names[n] = xstrdup(full);
        if (names[n])
            n++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    /* FindFirstFile order is not sorted on FAT; sort by name. */
    for (i = 1; i < n; ++i)
    {
        char *k = names[i];
        int j = i - 1;
        while (j >= 0 && _stricmp(names[j], k) > 0)
        {
            names[j + 1] = names[j];
            --j;
        }
        names[j + 1] = k;
    }
    for (i = 0; i < n; ++i)
    {
        pl_add(names[i]);
        free(names[i]);
    }
    free(names);
}

static void pl_load_m3u(const char *file, BOOL report)
{
    FILE *f = fopen(file, "r");
    char line[MAX_PATH * 2], dir[MAX_PATH], full[MAX_PATH];
    int added = 0;

    if (!f)
    {
        if (report)
            set_status("Cannot open %s", path_base(file));
        return;
    }
    path_dir(file, dir, sizeof(dir));
    while (fgets(line, sizeof(line), f))
    {
        size_t len = strlen(line);
        char *p = line;
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' '))
            line[--len] = '\0';
        if (_strnicmp(p, "File", 4) == 0 && strchr(p, '=')) /* .pls */
            p = strchr(p, '=') + 1;
        else if (!p[0] || p[0] == '#' || p[0] == '[' || strchr(p, '=') )
            continue;
        if ((p[0] && p[1] == ':') || p[0] == '\\' || p[0] == '/')
            xstrcpy(full, p, sizeof(full));
        else
            snprintf(full, sizeof(full), "%s%s", dir, p);
        pl_add(full);
        added++;
    }
    fclose(f);
    if (report)
        set_status("Loaded %d entries", added);
}

static BOOL pl_save_m3u(const char *file)
{
    FILE *f = fopen(file, "w");
    int i;
    if (!f)
        return FALSE;
    fprintf(f, "#EXTM3U\n");
    for (i = 0; i < g_pl_count; ++i)
    {
        fprintf(f, "#EXTINF:%d,%s\n", g_pl[i].len_ms >= 0 ? g_pl[i].len_ms / 1000 : -1, g_pl[i].title);
        fprintf(f, "%s\n", g_pl[i].path);
    }
    fclose(f);
    return TRUE;
}

/* Add a path from a drop, the command line or an Open dialog. */
static void pl_add_any(const char *path)
{
    if (dir_exists(path))
        pl_add_dir(path, 0);
    else if (ext_is_playlist(path))
        pl_load_m3u(path, FALSE);
    else
        pl_add(path);
}

static int pl_pick_next(BOOL user)
{
    if (g_pl_count == 0)
        return -1;
    if (S.shuffle && g_pl_count > 1)
    {
        int n;
        do
            n = rand() % g_pl_count;
        while (n == g_pl_cur);
        return n;
    }
    if (g_pl_cur + 1 < g_pl_count)
        return g_pl_cur + 1;
    if (S.repeat == REPEAT_ALL || user)
        return 0;
    return -1;
}

static void hist_push(int idx)
{
    if (idx < 0)
        return;
    if (g_hist_len == COUNTOF(g_hist))
    {
        memmove(g_hist, g_hist + 1, sizeof(g_hist) - sizeof(g_hist[0]));
        g_hist_len--;
    }
    g_hist[g_hist_len++] = idx;
}

/* ------------------------------------------------------------------------- */
/* Transport                                                                 */
/* ------------------------------------------------------------------------- */

static void update_window_title(void)
{
    char t[300];
    if (g_loaded)
        snprintf(t, sizeof(t), "%s - %s", g_cur_title, APP_NAME);
    else
        xstrcpy(t, APP_NAME, sizeof(t));
    SetWindowTextA(g_hwnd, t);
}

static BOOL play_index(int idx)
{
    int tries;
    /* Skip entries that fail to load, without looping forever. */
    for (tries = 0; tries < g_pl_count && idx >= 0 && idx < g_pl_count; ++tries)
    {
        if (eng_load(g_pl[idx].path))
        {
            if (g_pl_cur >= 0 && g_pl_cur != idx)
                hist_push(g_pl_cur);
            g_pl_cur = idx;
            g_pl_sel = idx;
            free(g_pl[idx].title);
            g_pl[idx].title = xstrdup(g_cur_title);
            if (!g_pl[idx].title)
                g_pl[idx].title = xstrdup("?");
            g_pl[idx].len_ms = g_len_ms;
            pl_ensure_visible(idx);
            if (!eng_play())
                set_status("Playback failed");
            update_window_title();
            ui_invalidate();
            return TRUE;
        }
        set_status("Cannot play %s", path_base(g_pl[idx].path));
        g_pl_cur = idx; /* advance past it */
        idx = pl_pick_next(FALSE);
    }
    update_window_title();
    return FALSE;
}

static void do_play(void)
{
    if (g_loaded)
    {
        if (g_playing && !g_paused)
        {
            /* Play while playing restarts, like the classic players. */
            eng_stop();
        }
        eng_play();
    }
    else if (g_pl_count)
        play_index(g_pl_sel >= 0 ? g_pl_sel : 0);
    else
        cmd(IDM_OPEN);
    ui_invalidate();
}

static void do_next(BOOL user)
{
    int n = pl_pick_next(user);
    if (n >= 0)
        play_index(n);
    else
    {
        eng_stop();
        ui_invalidate();
    }
}

static void do_prev(void)
{
    if (g_playing && eng_pos_ms() > 3000)
    {
        eng_seek_ms(0);
        return;
    }
    if (S.shuffle && g_hist_len > 0)
    {
        int idx = g_hist[--g_hist_len];
        int keep = g_hist_len;
        play_index(idx);
        g_hist_len = keep; /* going back must not re-record the jump */
        return;
    }
    if (g_pl_cur > 0)
        play_index(g_pl_cur - 1);
    else if (g_pl_count && S.repeat == REPEAT_ALL)
        play_index(g_pl_count - 1);
    else
        eng_seek_ms(0);
}

/* ------------------------------------------------------------------------- */
/* Export                                                                    */
/* ------------------------------------------------------------------------- */

static void pump_messages(void)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
    {
        if (msg.message == WM_QUIT)
        {
            g_export_cancel = TRUE;
            PostQuitMessage((int)msg.wParam);
            return;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

/* Render the loaded song to a file. The format follows the extension
 * (.wav/.flac/.mp3/.ogg/.opus); playback state is restored afterwards. */
static BOOL export_song(const char *file)
{
    BAEFileType type = BAE_WAVE_TYPE;
    BAECompressionType comp = BAE_COMPRESSION_NONE;
    const char *ext = path_ext(file);
    BAEResult r;
    int pos_before, i, last_pct = -1;
    BOOL was_playing, ok = TRUE;
    BAE_BOOL done = FALSE;
    DWORD last_pump = 0;

    if (!g_loaded || g_is_audio || !g_song || !g_mixer)
    {
        set_status("Export needs a MIDI/RMF song loaded");
        return FALSE;
    }
    if (0) {}
#if USE_FLAC_ENCODER == TRUE
    else if (_stricmp(ext, "flac") == 0) { type = BAE_FLAC_TYPE; comp = BAE_COMPRESSION_LOSSLESS; }
#endif
#if USE_MPEG_ENCODER == TRUE
    else if (_stricmp(ext, "mp3") == 0) { type = BAE_MPEG_TYPE; comp = BAE_COMPRESSION_MPEG_192; }
#endif
#if USE_VORBIS_ENCODER == TRUE
    else if (_stricmp(ext, "ogg") == 0) { type = BAE_VORBIS_TYPE; comp = BAE_COMPRESSION_VORBIS_256; }
#endif
#if USE_OPUS_ENCODER == TRUE
    else if (_stricmp(ext, "opus") == 0) { type = BAE_OPUS_TYPE; comp = BAE_COMPRESSION_OPUS_128; }
#endif

    pos_before = eng_pos_ms();
    was_playing = g_playing && !g_paused;
    BAESong_Stop(g_song, FALSE);
    g_playing = g_paused = FALSE;
    BAESong_SetMicrosecondPosition(g_song, 0);

    /* Same order as zefidi: open the file output first, then start the song. */
    r = BAEMixer_StartOutputToFile(g_mixer, (BAEPathName)file, type, comp);
    if (r != BAE_NO_ERROR)
    {
        errorbox("Export could not start (error %d).", (int)r);
        BAEMixer_ReengageAudio(g_mixer);
        g_pending_ms = pos_before;
        if (was_playing)
            eng_play();
        return FALSE;
    }
    g_exporting = TRUE;
    g_export_cancel = FALSE;
    g_export_pct = 0;

    BAESong_SetMicrosecondPosition(g_song, 0);
    BAESong_Preroll(g_song);
    BAESong_SetVelocityCurve(g_song, g_eff_curve);
    BAESong_SetLoops(g_song, 0);
    eng_apply_mutes();
    /* Flush reverb tails left from live playback. */
    BAEMixer_SetDefaultReverb(g_mixer, BAE_REVERB_NONE);
    eng_apply_reverb();
    if (BAESong_Start(g_song, 0) != BAE_NO_ERROR)
        ok = FALSE;
    for (i = 0; ok && i < 10; ++i)
    {
        BAEMixer_ServiceAudioOutputToFile(g_mixer);
        BAE_WaitMicroseconds(1000);
    }
    if (ok && BAEMixer_PrimeAudioOutputToFile(g_mixer, g_song) != BAE_NO_ERROR)
        ok = FALSE;

    while (ok && !g_export_cancel)
    {
        if (BAEMixer_ServiceAudioOutputToFile(g_mixer) != BAE_NO_ERROR)
        {
            ok = FALSE;
            break;
        }
        BAESong_IsDone(g_song, &done);
        if (done)
            break;
        if (GetTickCount() - last_pump > 50)
        {
            uint32_t us = 0;
            BAESong_GetMicrosecondPosition(g_song, &us);
            g_export_pct = g_len_ms > 0 ? clampi((int)((double)us / 1000.0 * 100.0 / g_len_ms), 0, 100) : 0;
            if (g_export_pct != last_pct)
            {
                last_pct = g_export_pct;
                ui_invalidate();
            }
            pump_messages();
            last_pump = GetTickCount();
        }
    }

#if USE_MPEG_ENCODER == TRUE
    if (ok && !g_export_cancel && type == BAE_MPEG_TYPE)
    {
        /* Let the encoder drain, as playbae does. */
        uint32_t lastSamples = 0, stable = 0;
        while (stable < 8)
        {
            uint32_t cur;
            BAEMixer_ServiceAudioOutputToFile(g_mixer);
            BAE_WaitMicroseconds(11000);
            cur = BAE_GetDeviceSamplesPlayedPosition();
            if (cur == lastSamples)
                stable++;
            else
            {
                stable = 0;
                lastSamples = cur;
            }
        }
    }
#endif

    BAEMixer_StopOutputToFile();
    BAESong_Stop(g_song, FALSE);
    g_exporting = FALSE;
    if (BAEMixer_ReengageAudio(g_mixer) != BAE_NO_ERROR)
        set_status("Audio device busy after export");

    eng_apply_loops();
    g_pending_ms = pos_before;
    if (was_playing)
        eng_play();

    if (g_export_cancel)
    {
        DeleteFileA(file);
        set_status("Export cancelled");
    }
    else if (!ok)
        errorbox("Export failed while writing %s.", path_base(file));
    else
        set_status("Exported %s", path_base(file));
    ui_invalidate();
    return ok && !g_export_cancel;
}

/* Ask where to export, then render. */
static void do_export(void)
{
    static const char *const exts[] = {"wav",
#if USE_FLAC_ENCODER == TRUE
                                       "flac",
#endif
#if USE_MPEG_ENCODER == TRUE
                                       "mp3",
#endif
#if USE_VORBIS_ENCODER == TRUE
                                       "ogg",
#endif
#if USE_OPUS_ENCODER == TRUE
                                       "opus",
#endif
    };
    char file[MAX_PATH];
    OPENFILENAMEA ofn;
    char filter[512];
    size_t fl = 0;

#define ADD_FILTER(desc, pat) \
    do { \
        size_t a = strlen(desc) + 1, b = strlen(pat) + 1; \
        memcpy(filter + fl, desc, a); fl += a; memcpy(filter + fl, pat, b); fl += b; \
    } while (0)

    if (!g_loaded || g_is_audio || !g_song)
    {
        set_status("Export needs a MIDI/RMF song loaded");
        return;
    }
    ADD_FILTER("WAV audio (*.wav)", "*.wav");
#if USE_FLAC_ENCODER == TRUE
    ADD_FILTER("FLAC audio (*.flac)", "*.flac");
#endif
#if USE_MPEG_ENCODER == TRUE
    ADD_FILTER("MP3 audio, 192 kbps (*.mp3)", "*.mp3");
#endif
#if USE_VORBIS_ENCODER == TRUE
    ADD_FILTER("Ogg Vorbis (*.ogg)", "*.ogg");
#endif
#if USE_OPUS_ENCODER == TRUE
    ADD_FILTER("Opus (*.opus)", "*.opus");
#endif
    filter[fl] = '\0';
#undef ADD_FILTER

    title_from_path(g_cur_path, file, sizeof(file));
    strncat(file, ".wav", sizeof(file) - strlen(file) - 1);
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400A; /* Win9x rejects the bigger struct */
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = sizeof(file);
    ofn.lpstrDefExt = "wav";
    ofn.lpstrTitle = "Export song";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetSaveFileNameA(&ofn))
        return;

    /* The old dialog keeps the suggested ".wav" when another format is
     * picked: let the chosen format win in that case. */
    if (ofn.nFilterIndex > 1 && (int)ofn.nFilterIndex <= COUNTOF(exts) && _stricmp(path_ext(file), "wav") == 0)
    {
        char *dot = strrchr(file, '.');
        if (dot && (size_t)(dot - file) + 1 + strlen(exts[ofn.nFilterIndex - 1]) < sizeof(file))
            strcpy(dot + 1, exts[ofn.nFilterIndex - 1]);
    }
    export_song(file);
}

/* ------------------------------------------------------------------------- */
/* File dialogs                                                              */
/* ------------------------------------------------------------------------- */

static void build_open_filter(char *out, size_t size)
{
    size_t n = 0;
    int i;
    char pats[1024];
    size_t pl = 0;

    pats[0] = '\0';
    for (i = 0; i < COUNTOF(kExts); ++i)
        pl += (size_t)snprintf(pats + pl, sizeof(pats) - pl, "%s*.%s", i ? ";" : "", kExts[i]);
    strncat(pats, ";*.m3u;*.pls", sizeof(pats) - strlen(pats) - 1);

#define PUT(s) do { size_t l = strlen(s) + 1; if (n + l < size) { memcpy(out + n, s, l); n += l; } } while (0)
    PUT("All supported files");
    PUT(pats);
    PUT("MIDI and RMF songs");
    PUT("*.mid;*.midi;*.kar;*.smf;*.rmi;*.rmf;*.xmf;*.mxmf;*.zmf");
    PUT("Playlists (*.m3u, *.pls)");
    PUT("*.m3u;*.pls");
    PUT("All files (*.*)");
    PUT("*.*");
#undef PUT
    if (n < size)
        out[n] = '\0';
}

/* Multi-select Open. Calls fn for each picked path; returns count. */
static int open_files_dialog(const char *title, const char *filter, BOOL multi, void (*fn)(const char *))
{
    static char buf[16384];
    OPENFILENAMEA ofn;
    int count = 0;

    buf[0] = '\0';
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400A;
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buf;
    ofn.nMaxFile = sizeof(buf);
    ofn.lpstrTitle = title;
    ofn.lpstrInitialDir = S.last_dir[0] ? S.last_dir : NULL;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER |
                (multi ? OFN_ALLOWMULTISELECT : 0);
    if (!GetOpenFileNameA(&ofn))
        return 0;

    if (multi && buf[strlen(buf) + 1] != '\0')
    {
        /* Directory, then NUL separated names, ending with a double NUL. */
        const char *dir = buf;
        const char *name = buf + strlen(buf) + 1;
        char full[MAX_PATH];
        xstrcpy(S.last_dir, dir, sizeof(S.last_dir));
        for (; *name; name += strlen(name) + 1)
        {
            size_t dl = strlen(dir);
            snprintf(full, sizeof(full), "%s%s%s", dir, (dl && dir[dl - 1] == '\\') ? "" : "\\", name);
            fn(full);
            count++;
        }
    }
    else
    {
        path_dir(buf, S.last_dir, sizeof(S.last_dir));
        fn(buf);
        count = 1;
    }
    return count;
}

static BOOL browse_folder(char *out, const char *title)
{
    BROWSEINFOA bi;
    LPITEMIDLIST pidl;
    BOOL ok = FALSE;

    memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = g_hwnd;
    bi.pszDisplayName = out;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS;
    pidl = SHBrowseForFolderA(&bi);
    if (pidl)
    {
        ok = SHGetPathFromIDListA(pidl, out) ? TRUE : FALSE;
        CoTaskMemFree(pidl);
    }
    return ok;
}

static void add_one(const char *p)
{
    pl_add_any(p);
}

/* ------------------------------------------------------------------------- */
/* Drawing primitives                                                        */
/* ------------------------------------------------------------------------- */

/* Opaque ExtTextOut is the cheapest solid fill GDI has (no brush objects). */
static void fill(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    RECT r;
    if (w <= 0 || h <= 0)
        return;
    r.left = x;
    r.top = y;
    r.right = x + w;
    r.bottom = y + h;
    SetBkColor(dc, c);
    ExtTextOutA(dc, 0, 0, ETO_OPAQUE, &r, NULL, 0, NULL);
}

static void fillr(HDC dc, const RECT *r, COLORREF c)
{
    fill(dc, r->left, r->top, r->right - r->left, r->bottom - r->top, c);
}

static void bevel(HDC dc, const RECT *r, BOOL raised)
{
    COLORREF tl = raised ? COL_HI : COL_LO, br = raised ? COL_LO : COL_HI;
    int w = r->right - r->left, h = r->bottom - r->top;
    fill(dc, r->left, r->top, w, 1, tl);
    fill(dc, r->left, r->top, 1, h, tl);
    fill(dc, r->left, r->bottom - 1, w, 1, br);
    fill(dc, r->right - 1, r->top, 1, h, br);
}

static void text(HDC dc, int x, int y, const char *s, COLORREF c)
{
    SetTextColor(dc, c);
    TextOutA(dc, x, y, s, (int)strlen(s));
}

static void text_in(HDC dc, const RECT *r, const char *s, COLORREF c, UINT fmt)
{
    RECT rr = *r;
    SetTextColor(dc, c);
    DrawTextA(dc, s, -1, &rr, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
}

static int text_w(HDC dc, const char *s)
{
    SIZE sz;
    GetTextExtentPoint32A(dc, s, (int)strlen(s), &sz);
    return sz.cx;
}

static void tri(HDC dc, int x1, int y1, int x2, int y2, int x3, int y3, COLORREF c)
{
    POINT p[3];
    HBRUSH b = CreateSolidBrush(c);
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
    p[0].x = x1; p[0].y = y1;
    p[1].x = x2; p[1].y = y2;
    p[2].x = x3; p[2].y = y3;
    Polygon(dc, p, 3);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(pen);
}

enum { G_PREV, G_PLAY, G_PAUSE, G_STOP, G_NEXT, G_EJECT };

static void glyph(HDC dc, int kind, const RECT *r, COLORREF c)
{
    int cx = (r->left + r->right) / 2, cy = (r->top + r->bottom) / 2;
    switch (kind)
    {
    case G_PLAY:
        tri(dc, cx - 3, cy - 5, cx - 3, cy + 5, cx + 4, cy, c);
        break;
    case G_PAUSE:
        fill(dc, cx - 4, cy - 5, 3, 10, c);
        fill(dc, cx + 1, cy - 5, 3, 10, c);
        break;
    case G_STOP:
        fill(dc, cx - 4, cy - 4, 9, 9, c);
        break;
    case G_PREV:
        fill(dc, cx - 6, cy - 4, 2, 9, c);
        tri(dc, cx, cy - 4, cx, cy + 4, cx - 4, cy, c);
        tri(dc, cx + 5, cy - 4, cx + 5, cy + 4, cx + 1, cy, c);
        break;
    case G_NEXT:
        tri(dc, cx - 5, cy - 4, cx - 5, cy + 4, cx - 1, cy, c);
        tri(dc, cx, cy - 4, cx, cy + 4, cx + 4, cy, c);
        fill(dc, cx + 5, cy - 4, 2, 9, c);
        break;
    case G_EJECT:
        tri(dc, cx - 5, cy + 1, cx + 5, cy + 1, cx, cy - 5, c);
        fill(dc, cx - 5, cy + 3, 11, 2, c);
        break;
    }
}

static BOOL is_down(int id)
{
    return g_pressed == id && g_press_in;
}

static void button(HDC dc, int id, const char *label, int led)
{
    RECT r = g_rc[id];
    BOOL dn = is_down(id);
    if (!g_rc_on[id])
        return;
    fillr(dc, &r, dn ? COL_BTN_DN : COL_BTN);
    bevel(dc, &r, !dn);
    if (dn)
        OffsetRect(&r, 1, 1);
    if (led >= 0)
    {
        fill(dc, r.left + 4, (r.top + r.bottom) / 2 - 2, 4, 4, led ? COL_LED_ON : COL_LED_OFF);
        r.left += 8;
    }
    if (label)
        text_in(dc, &r, label, COL_TXT, DT_CENTER);
}

static void glyph_button(HDC dc, int id, int kind, BOOL lit)
{
    RECT r = g_rc[id];
    BOOL dn = is_down(id);
    fillr(dc, &r, dn ? COL_BTN_DN : COL_BTN);
    bevel(dc, &r, !dn);
    if (dn)
        OffsetRect(&r, 1, 1);
    glyph(dc, kind, &r, lit ? COL_LED_ON : COL_TXT);
}

/* Horizontal slider: track, fill to value, thumb. frac 0..1. */
static void slider(HDC dc, int id, double frac, COLORREF fillc, double notch)
{
    RECT r = g_rc[id], t;
    int w = r.right - r.left, x;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    t.left = r.left;
    t.right = r.right;
    t.top = (r.top + r.bottom) / 2 - 2;
    t.bottom = t.top + 5;
    fillr(dc, &t, COL_BG2);
    bevel(dc, &t, FALSE);
    x = r.left + (int)(frac * (w - 8));
    fill(dc, t.left + 1, t.top + 1, x + 4 - t.left - 1, 3, fillc);
    if (notch >= 0)
        fill(dc, r.left + 4 + (int)(notch * (w - 8)), t.bottom, 1, 2, COL_TXT_DIM);
    {
        RECT th;
        th.left = x;
        th.right = x + 8;
        th.top = r.top;
        th.bottom = r.bottom;
        fillr(dc, &th, is_down(id) ? COL_ACCENT : COL_BTN);
        bevel(dc, &th, TRUE);
    }
}

static double slider_frac(int id, int mx)
{
    RECT r = g_rc[id];
    double f = (double)(mx - r.left - 4) / (double)(r.right - r.left - 8);
    return f < 0 ? 0 : (f > 1 ? 1 : f);
}

/* 7-segment digits: bit 0 = a (top) ... bit 6 = g (middle). */
static const unsigned char kSeg[11] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F, 0x40};

static void seg_digit(HDC dc, int x, int y, int d, BOOL lit)
{
    const int w = 10, h = 18, t = 2, hh = h / 2;
    unsigned char m = d >= 0 ? kSeg[d] : 0;
    COLORREF on = lit ? COL_LCD_ON : COL_LCD_DIM;
#define SEG(bit, sx, sy, sw, sh) fill(dc, sx, sy, sw, sh, (m & (bit)) ? on : COL_LCD_DIM)
    SEG(0x01, x + 2, y, w - 4, t);
    SEG(0x02, x + w - t, y + 2, t, hh - 3);
    SEG(0x04, x + w - t, y + hh + 1, t, hh - 3);
    SEG(0x08, x + 2, y + h - t, w - 4, t);
    SEG(0x10, x, y + hh + 1, t, hh - 3);
    SEG(0x20, x, y + 2, t, hh - 3);
    SEG(0x40, x + 2, y + hh - 1, w - 4, t);
#undef SEG
}

/* ------------------------------------------------------------------------- */
/* Layout                                                                    */
/* ------------------------------------------------------------------------- */

static void R(int id, int x, int y, int w, int h)
{
    SetRect(&g_rc[id], x, y, x + w, y + h);
    g_rc_on[id] = TRUE;
}

static void ui_relayout(void)
{
    int y, i;
    memset(g_rc, 0, sizeof(g_rc));
    memset(g_rc_on, 0, sizeof(g_rc_on));

    R(C_MENU, 3, 2, 11, 10);
    R(C_MIN, WIN_W - 40, 2, 11, 10);
    R(C_SHADE, WIN_W - 28, 2, 11, 10);
    R(C_CLOSE, WIN_W - 15, 2, 11, 10);
    if (S.shade)
    {
        g_win_h = TITLE_H;
        return;
    }

    R(C_TIME, LCD_X + 2, LCD_Y + 2, 116, 26);
    R(C_VIS, LCD_X + 4, LCD_Y + 32, 112, 36);
    R(C_INFO, LCD_X + 124, LCD_Y + 2, LCD_W - 128, LCD_H - 4);
    R(C_SEEK, 6, 94, 388, 10);

    for (i = 0; i < 6; ++i)
        R(C_PREV + i, 6 + i * 28, 108, 26, 20);
    R(C_VOL, 206, 110, 188, 16);

    R(C_SHUF, 6, 132, 48, 14);
    R(C_REP, 58, 132, 58, 14);
    R(C_BANK, 128, 132, 64, 14);
    R(C_EXPORT, 196, 132, 64, 14);
    R(C_FX, 300, 132, 44, 14);
    R(C_PL, 348, 132, 46, 14);

    y = MAIN_H;
    if (S.show_fx)
    {
        for (i = 0; i < 16; ++i)
            R(C_CH0 + i, 8 + i * 24, y + 6, 22, 34);
        R(C_TEMPO, 52, y + 45, 150, 14);
        R(C_KEY_DN, 290, y + 45, 16, 14);
        R(C_KEY_VAL, 308, y + 45, 36, 14);
        R(C_KEY_UP, 346, y + 45, 16, 14);
        R(C_REV_PREV, 52, y + 64, 14, 14);
        R(C_REV_NAME, 68, y + 64, 162, 14);
        R(C_REV_NEXT, 232, y + 64, 14, 14);
        R(C_CHORUS, 256, y + 64, 66, 14);
        R(C_LFO, 326, y + 64, 66, 14);
        R(C_MODE_PREV, 52, y + 83, 14, 14);
        R(C_MODE_NAME, 68, y + 83, 162, 14);
        R(C_MODE_NEXT, 232, y + 83, 14, 14);
        R(C_KARAOKE, 256, y + 83, 66, 14);
        R(C_EMBED, 326, y + 83, 66, 14);
        y += FX_H;
    }
    if (S.show_pl)
    {
        R(C_PL_LIST, 6, y + 4, 376, PL_ROWS * PL_ROW_H);
        R(C_PL_SCROLL, 384, y + 4, 10, PL_ROWS * PL_ROW_H);
        R(C_PL_ADD, 6, y + 128, 40, 16);
        R(C_PL_ADDDIR, 48, y + 128, 40, 16);
        R(C_PL_REM, 90, y + 128, 40, 16);
        R(C_PL_CLR, 132, y + 128, 40, 16);
        R(C_PL_LOAD, 174, y + 128, 40, 16);
        R(C_PL_SAVE, 216, y + 128, 40, 16);
        y += PL_H;
    }
    g_win_h = y;
}

/* Apply layout to the window size (shade/panel toggles). */
static void ui_resize(void)
{
    RECT wr, wa;
    ui_relayout();
    GetWindowRect(g_hwnd, &wr);
    /* Keep the bottom edge on screen when a panel opens near the taskbar. */
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0) && wr.top + g_win_h > wa.bottom)
        wr.top = wa.bottom - g_win_h > wa.top ? wa.bottom - g_win_h : wa.top;
    SetWindowPos(g_hwnd, NULL, wr.left, wr.top, WIN_W, g_win_h, SWP_NOZORDER | SWP_NOACTIVATE);
    ui_invalidate();
}

static void ui_invalidate(void)
{
    if (g_hwnd)
        InvalidateRect(g_hwnd, NULL, FALSE);
}

/* ------------------------------------------------------------------------- */
/* Painting                                                                  */
/* ------------------------------------------------------------------------- */

static void paint_titlebar(HDC dc)
{
    RECT r;
    int i;
    BOOL active = GetForegroundWindow() == g_hwnd;
    COLORREF base = active ? COL_TITLE : COL_BG2;

    fill(dc, 0, 0, WIN_W, TITLE_H, base);
    for (i = 3; i < TITLE_H - 2; i += 3)
        fill(dc, 16, i, WIN_W - 60, 1, active ? COL_TITLE2 : COL_BG);
    r = g_rc[C_MENU];
    fillr(dc, &r, is_down(C_MENU) ? COL_BTN_DN : COL_BTN);
    bevel(dc, &r, !is_down(C_MENU));
    fill(dc, r.left + 3, r.top + 3, 5, 1, COL_TXT);
    fill(dc, r.left + 3, r.top + 5, 5, 1, COL_TXT);
    fill(dc, r.left + 3, r.top + 7, 5, 1, COL_TXT);

    for (i = C_MIN; i <= C_CLOSE; ++i)
    {
        r = g_rc[i];
        fillr(dc, &r, is_down(i) ? COL_BTN_DN : COL_BTN);
        bevel(dc, &r, !is_down(i));
        if (i == C_MIN)
            fill(dc, r.left + 3, r.bottom - 4, 5, 2, COL_TXT);
        else if (i == C_SHADE)
        {
            fill(dc, r.left + 3, r.top + 3, 5, 1, COL_TXT);
            fill(dc, r.left + 3, r.top + 3, 1, 4, COL_TXT);
            fill(dc, r.left + 7, r.top + 3, 1, 4, COL_TXT);
            fill(dc, r.left + 3, r.top + 6, 5, 1, COL_TXT);
        }
        else
        {
            int k;
            for (k = 0; k < 5; ++k)
            {
                fill(dc, r.left + 3 + k, r.top + 3 + k, 1, 1, COL_TXT);
                fill(dc, r.left + 7 - k, r.top + 3 + k, 1, 1, COL_TXT);
            }
        }
    }

    SelectObject(dc, g_font_small);
    if (S.shade)
    {
        /* Window shade: a one-line LCD with state, time and title. */
        char line[300], t[16];
        RECT lcd;
        SetRect(&lcd, 18, 2, WIN_W - 44, TITLE_H - 2);
        fillr(dc, &lcd, COL_LCD);
        fmt_time(t, sizeof(t), g_drag_ms >= 0 ? g_drag_ms : eng_pos_ms());
        snprintf(line, sizeof(line), "%s %s  %s", g_playing ? (g_paused ? "||" : ">") : "[]", t,
                 g_loaded ? g_cur_title : APP_NAME);
        lcd.left += 3;
        text_in(dc, &lcd, line, COL_LCD_ON, DT_LEFT | DT_END_ELLIPSIS);
    }
    else
    {
        RECT tr;
        SetRect(&tr, 16, 0, WIN_W - 44, TITLE_H);
        fill(dc, WIN_W / 2 - 54, 1, 108, TITLE_H - 2, base);
        text_in(dc, &tr, "ZEFIDI  MINI", active ? COL_TXT : COL_TXT_DIM, DT_CENTER);
    }
}

static void paint_visualizer(HDC dc)
{
    RECT v = g_rc[C_VIS];
    int i;

    if (S.vis == VIS_OFF)
        return;
    if (S.vis == VIS_SCOPE)
    {
        int w = v.right - v.left, h = v.bottom - v.top, mid = v.top + h / 2, x, lasty = mid;
        fill(dc, v.left, mid, w, 1, COL_LCD_DIM);
        if (g_scope_n > 1 && g_playing && !g_paused)
        {
            for (x = 0; x < w; ++x)
            {
                int idx = (int)((double)x * (g_scope_n - 1) / (w - 1));
                int s = ((int)g_scope_l[idx] + (int)g_scope_r[idx]) / 2;
                int y = mid - s * (h / 2 - 1) / 32768;
                int y0 = lasty < y ? lasty : y, y1 = lasty < y ? y : lasty;
                fill(dc, v.left + x, y0, 1, y1 - y0 + 1, COL_LCD_ON);
                lasty = y;
            }
        }
        return;
    }

    if (g_is_audio)
    {
        /* PCM files have no MIDI channels: show L/R output levels. */
        float lv[2];
        int k;
        lv[0] = g_out_l;
        lv[1] = g_out_r;
        for (k = 0; k < 2; ++k)
        {
            int bx = v.left + 6 + k * 54, bw = 46;
            int segs = 12, sh = (v.bottom - v.top) / segs, lit = (int)(lv[k] * segs + 0.5f), s;
            for (s = 0; s < segs; ++s)
            {
                COLORREF c = s >= lit ? COL_LCD_DIM : (s >= segs - 2 ? COL_RED : s >= segs - 4 ? COL_YEL : COL_LCD_ON);
                fill(dc, bx, v.bottom - (s + 1) * sh, bw, sh - 1, c);
            }
        }
        return;
    }

    for (i = 0; i < 16; ++i)
    {
        int bx = v.left + i * 7, segs = 12, sh = (v.bottom - v.top) / segs;
        int lit = (int)(g_vu[i] * segs + 0.5f), pk = (int)(g_vu_peak[i] * segs + 0.5f), s;
        for (s = 0; s < segs; ++s)
        {
            COLORREF c;
            if (s < lit)
                c = s >= segs - 2 ? COL_RED : (s >= segs - 4 ? COL_YEL : COL_LCD_ON);
            else if (pk > 0 && s == pk - 1)
                c = COL_LCD_MID;
            else
                c = COL_LCD_DIM;
            fill(dc, bx, v.bottom - (s + 1) * sh, 6, sh - 1, c);
        }
    }
}

static void lcd_line(HDC dc, int row, const char *s, COLORREF c)
{
    RECT r = g_rc[C_INFO];
    r.top = LCD_Y + 3 + row * 13;
    r.bottom = r.top + 13;
    text_in(dc, &r, s, c, DT_LEFT | DT_END_ELLIPSIS);
}

static void paint_lcd(HDC dc)
{
    RECT lcd, r;
    char buf[300];
    int pos, shown, x;
    BOOL neg = FALSE;

    SetRect(&lcd, LCD_X, LCD_Y, LCD_X + LCD_W, LCD_Y + LCD_H);
    fillr(dc, &lcd, COL_LCD);
    bevel(dc, &lcd, FALSE);
    fill(dc, LCD_X + 121, LCD_Y + 4, 1, LCD_H - 8, COL_LCD_DIM);

    /* Play state glyph */
    r = g_rc[C_TIME];
    if (g_playing && !g_paused)
        tri(dc, r.left + 3, r.top + 4, r.left + 3, r.top + 12, r.left + 9, r.top + 8, COL_LCD_ON);
    else if (g_paused)
    {
        fill(dc, r.left + 3, r.top + 4, 2, 9, COL_LCD_ON);
        fill(dc, r.left + 7, r.top + 4, 2, 9, COL_LCD_ON);
    }
    else
        fill(dc, r.left + 3, r.top + 5, 7, 7, g_loaded ? COL_LCD_MID : COL_LCD_DIM);

    /* Time: elapsed or remaining, blinking while paused */
    pos = g_drag_ms >= 0 ? g_drag_ms : eng_pos_ms();
    shown = pos;
    if (S.remaining && g_len_ms > 0)
    {
        shown = g_len_ms - pos;
        if (shown < 0)
            shown = 0;
        neg = TRUE;
    }
    {
        int s = shown / 1000, m = s / 60, blink_off = g_paused && ((GetTickCount() / 500) & 1);
        BOOL lit = g_loaded && !blink_off;
        if (m > 99)
            m = 99;
        s %= 60;
        x = r.left + 18;
        seg_digit(dc, x, r.top + 3, neg ? 10 : -1, lit && neg);
        x += 14;
        seg_digit(dc, x, r.top + 3, m / 10, lit);
        seg_digit(dc, x + 13, r.top + 3, m % 10, lit);
        fill(dc, x + 27, r.top + 8, 2, 2, lit ? COL_LCD_ON : COL_LCD_DIM);
        fill(dc, x + 27, r.top + 14, 2, 2, lit ? COL_LCD_ON : COL_LCD_DIM);
        seg_digit(dc, x + 32, r.top + 3, s / 10, lit);
        seg_digit(dc, x + 45, r.top + 3, s % 10, lit);
    }
    paint_visualizer(dc);

    /* Line 0: scrolling title */
    SelectObject(dc, g_font);
    r = g_rc[C_INFO];
    r.top = LCD_Y + 2;
    r.bottom = r.top + 14;
    {
        char tl[16];
        HRGN clip;
        int tw;
        fmt_time(tl, sizeof(tl), g_loaded ? g_len_ms : -1);
        if (g_loaded)
            snprintf(buf, sizeof(buf), "%d. %s (%s)", g_pl_cur >= 0 ? g_pl_cur + 1 : 1, g_cur_title, tl);
        else
            snprintf(buf, sizeof(buf), "%s - drop files here or press L", APP_NAME);
        tw = text_w(dc, buf);
        clip = CreateRectRgn(r.left, r.top, r.right, r.bottom);
        SelectClipRgn(dc, clip);
        if (tw <= r.right - r.left)
            text(dc, r.left, r.top, buf, COL_LCD_ON);
        else
        {
            int gap = 40, period = tw + gap, off = g_marquee_x % period;
            text(dc, r.left - off, r.top, buf, COL_LCD_ON);
            text(dc, r.left - off + period, r.top, buf, COL_LCD_ON);
            text(dc, r.left - off + period - gap + 14, r.top, "***", COL_LCD_MID);
        }
        SelectClipRgn(dc, NULL);
        DeleteObject(clip);
    }

    /* Line 1: format details */
    SelectObject(dc, g_font_small);
    if (!g_audio_ok)
        xstrcpy(buf, "NO AUDIO DEVICE - check Options > Output", sizeof(buf));
    else
    {
        static BAEAudioInfo info;
        uint32_t cpu = 0;
        int voices = 0;
        if (g_mixer && g_playing && !g_is_audio && BAEMixer_GetRealtimeStatus(g_mixer, &info) == BAE_NO_ERROR)
            voices = info.voicesActive;
        if (g_mixer)
            BAEMixer_GetCPULoadInPercent(g_mixer, &cpu);
        snprintf(buf, sizeof(buf), "%s  %d.%dKHZ  %s  %s  %d/%dV  CPU %u%%",
                 g_loaded ? g_cur_kind : "----", g_eff_rate / 1000, (g_eff_rate % 1000) / 100,
                 S.stereo ? "STEREO" : "MONO", kTerpNames[g_eff_terp], voices, S.voices, (unsigned)cpu);
    }
    lcd_line(dc, 1, buf, COL_LCD_MID);

    snprintf(buf, sizeof(buf), "BANK: %s%s", g_bank_name, g_embedded_active ? "  +EMBEDDED" : "");
    lcd_line(dc, 2, buf, COL_LCD_MID);

    /* Line 3: export progress, status, lyrics or reverb */
    buf[0] = '\0';
    if (g_exporting)
        snprintf(buf, sizeof(buf), "EXPORTING... %d%%   (ESC cancels)", g_export_pct);
    else if (g_status[0] && GetTickCount() < g_status_until)
        xstrcpy(buf, g_status, sizeof(buf));
    else
    {
        EnterCriticalSection(&g_lyr_cs);
        if (S.karaoke && (g_lyr_line[0] || g_lyr_prev[0]))
            snprintf(buf, sizeof(buf), "\x95 %s", g_lyr_line[0] ? g_lyr_line : g_lyr_prev);
        LeaveCriticalSection(&g_lyr_cs);
        if (!buf[0])
            snprintf(buf, sizeof(buf), "REVERB: %s", kReverbNames[S.reverb - 1]);
    }
    lcd_line(dc, 3, buf, (g_exporting || (g_status[0] && GetTickCount() < g_status_until)) ? COL_ACCENT : COL_LCD_ON);

    {
        char modebuf[24];
        if (mode_poly_now() > 0)
            snprintf(modebuf, sizeof(modebuf), "%s %dV", kModeNames[S.mode], mode_poly_now());
        else
            xstrcpy(modebuf, kModeNames[S.mode], sizeof(modebuf));
    snprintf(buf, sizeof(buf), "TEMPO %d%%   KEY %+d   %s%s%s", S.tempo, S.transpose,
             modebuf, S.shuffle ? "   SHUF" : "",
             S.repeat == REPEAT_ALL ? "   REP" : S.repeat == REPEAT_ONE ? "   REP 1" : "");
    }
    lcd_line(dc, 4, buf, COL_LCD_MID);
}

static void paint_main(HDC dc)
{
    RECT r;
    int pos, i;
    static const int glyphs[6] = {G_PREV, G_PLAY, G_PAUSE, G_STOP, G_NEXT, G_EJECT};

    paint_lcd(dc);

    /* Seek bar (doubles as export progress) */
    r = g_rc[C_SEEK];
    fillr(dc, &r, COL_BG2);
    bevel(dc, &r, FALSE);
    pos = g_drag_ms >= 0 ? g_drag_ms : eng_pos_ms();
    if (g_exporting)
        fill(dc, r.left + 1, r.top + 1, (r.right - r.left - 2) * g_export_pct / 100, r.bottom - r.top - 2, COL_ACCENT);
    else if (g_loaded && g_len_ms > 0)
    {
        int w = r.right - r.left - 14;
        int x = r.left + (int)((double)clampi(pos, 0, g_len_ms) / g_len_ms * w);
        RECT th;
        fill(dc, r.left + 1, r.top + 3, x - r.left, 4, COL_LCD_MID);
        SetRect(&th, x, r.top, x + 14, r.bottom);
        fillr(dc, &th, is_down(C_SEEK) ? COL_ACCENT : COL_BTN);
        bevel(dc, &th, TRUE);
    }

    SelectObject(dc, g_font_small);
    for (i = 0; i < 6; ++i)
        glyph_button(dc, C_PREV + i, glyphs[i],
                     (i == 1 && g_playing && !g_paused) || (i == 2 && g_paused));

    text(dc, 178, 113, "VOL", COL_TXT_DIM);
    slider(dc, C_VOL, S.volume / 100.0, COL_LCD_ON, -1);

    button(dc, C_SHUF, "SHUF", S.shuffle);
    button(dc, C_REP, S.repeat == REPEAT_ONE ? "REP 1" : "REP", S.repeat != REPEAT_OFF);
    button(dc, C_BANK, "BANK...", -1);
    button(dc, C_EXPORT, "EXPORT...", -1);
    button(dc, C_FX, "FX", S.show_fx);
    button(dc, C_PL, "PL", S.show_pl);
}

static void paint_fx(HDC dc)
{
    int y = MAIN_H, i;
    char buf[32];
    RECT r;
    BOOL midi = !g_is_audio;

    SetRect(&r, 4, y + 2, WIN_W - 4, y + FX_H - 2);
    fillr(dc, &r, COL_BG2);
    bevel(dc, &r, FALSE);

    SelectObject(dc, g_font_small);
    for (i = 0; i < 16; ++i)
    {
        RECT c = g_rc[C_CH0 + i], m;
        int segs = 8, sh, lit, s;
        fillr(dc, &c, COL_LCD);
        bevel(dc, &c, is_down(C_CH0 + i) ? FALSE : TRUE);
        SetRect(&m, c.left + 4, c.top + 3, c.right - 4, c.bottom - 13);
        sh = (m.bottom - m.top) / segs;
        lit = g_ch_on[i] && midi ? (int)(g_vu[i] * segs + 0.5f) : 0;
        for (s = 0; s < segs; ++s)
        {
            COLORREF col = s < lit ? (s >= segs - 1 ? COL_RED : s >= segs - 3 ? COL_YEL : COL_LCD_ON) : COL_LCD_DIM;
            fill(dc, m.left, m.bottom - (s + 1) * sh, m.right - m.left, sh - 1, col);
        }
        snprintf(buf, sizeof(buf), "%d", i + 1);
        SetRect(&m, c.left, c.bottom - 13, c.right, c.bottom - 1);
        text_in(dc, &m, buf, g_ch_on[i] ? COL_LCD_ON : COL_RED, DT_CENTER);
    }

    text(dc, 10, y + 46, "TEMPO", COL_TXT_DIM);
    slider(dc, C_TEMPO, (S.tempo - 25) / 175.0, COL_ACCENT, 75.0 / 175.0);
    snprintf(buf, sizeof(buf), "%d%%", S.tempo);
    text(dc, 208, y + 46, buf, COL_TXT);
    text(dc, 258, y + 46, "KEY", COL_TXT_DIM);
    button(dc, C_KEY_DN, "-", -1);
    r = g_rc[C_KEY_VAL];
    fillr(dc, &r, COL_LCD);
    bevel(dc, &r, FALSE);
    snprintf(buf, sizeof(buf), "%+d", S.transpose);
    text_in(dc, &r, buf, S.transpose ? COL_ACCENT : COL_LCD_ON, DT_CENTER);
    button(dc, C_KEY_UP, "+", -1);

    text(dc, 10, y + 65, "REVERB", COL_TXT_DIM);
    button(dc, C_REV_PREV, "<", -1);
    r = g_rc[C_REV_NAME];
    fillr(dc, &r, COL_LCD);
    bevel(dc, &r, FALSE);
    text_in(dc, &r, kReverbNames[S.reverb - 1], COL_LCD_ON, DT_CENTER);
    button(dc, C_REV_NEXT, ">", -1);
    button(dc, C_CHORUS, "CL.CHORUS", S.chorus);
    button(dc, C_LFO, "CL.LFO", S.lfo);

    text(dc, 10, y + 84, "MODE", COL_TXT_DIM);
    button(dc, C_MODE_PREV, "<", -1);
    r = g_rc[C_MODE_NAME];
    fillr(dc, &r, COL_LCD);
    bevel(dc, &r, FALSE);
    text_in(dc, &r, kModeNames[S.mode], S.mode ? COL_ACCENT : COL_LCD_ON, DT_CENTER);
    button(dc, C_MODE_NEXT, ">", -1);
    button(dc, C_KARAOKE, "KARAOKE", S.karaoke);
    button(dc, C_EMBED, "EMB.BANK", S.embedded);
}

static void paint_playlist(HDC dc)
{
    RECT list = g_rc[C_PL_LIST], sb = g_rc[C_PL_SCROLL], r;
    int i, total = 0, unknown = 0;
    char buf[300], tl[16];
    int y0 = list.top - 4;

    SetRect(&r, 4, y0 + 2, WIN_W - 4, y0 + PL_H - 2);
    fillr(dc, &r, COL_BG2);
    bevel(dc, &r, FALSE);
    fillr(dc, &list, COL_LCD);

    SelectObject(dc, g_font_small);
    for (i = 0; i < PL_ROWS && g_pl_top + i < g_pl_count; ++i)
    {
        int idx = g_pl_top + i;
        RECT row;
        COLORREF c = idx == g_pl_cur ? RGB(255, 255, 255) : COL_LCD_ON;
        SetRect(&row, list.left, list.top + i * PL_ROW_H, list.right, list.top + (i + 1) * PL_ROW_H);
        if (idx == g_pl_sel)
            fillr(dc, &row, g_list_focus ? COL_SEL : RGB(20, 30, 70));
        fmt_time(tl, sizeof(tl), g_pl[idx].len_ms);
        row.right -= 4;
        text_in(dc, &row, g_pl[idx].len_ms >= 0 ? tl : "", c, DT_RIGHT);
        row.right -= 36;
        row.left += 3;
        snprintf(buf, sizeof(buf), "%d. %s", idx + 1, g_pl[idx].title);
        text_in(dc, &row, buf, c, DT_LEFT | DT_END_ELLIPSIS);
    }
    if (!g_pl_count)
    {
        r = list;
        text_in(dc, &r, "Playlist is empty: drag files or folders here", COL_LCD_MID, DT_CENTER);
    }

    /* Scrollbar */
    fillr(dc, &sb, COL_BG);
    bevel(dc, &sb, FALSE);
    if (g_pl_count > PL_ROWS)
    {
        int h = sb.bottom - sb.top;
        int th = h * PL_ROWS / g_pl_count;
        int ty;
        RECT t;
        if (th < 10)
            th = 10;
        ty = sb.top + (h - th) * g_pl_top / (g_pl_count - PL_ROWS);
        SetRect(&t, sb.left, ty, sb.right, ty + th);
        fillr(dc, &t, is_down(C_PL_SCROLL) ? COL_ACCENT : COL_BTN);
        bevel(dc, &t, TRUE);
    }

    button(dc, C_PL_ADD, "+FILE", -1);
    button(dc, C_PL_ADDDIR, "+DIR", -1);
    button(dc, C_PL_REM, "REM", -1);
    button(dc, C_PL_CLR, "CLR", -1);
    button(dc, C_PL_LOAD, "LOAD", -1);
    button(dc, C_PL_SAVE, "SAVE", -1);

    for (i = 0; i < g_pl_count; ++i)
    {
        if (g_pl[i].len_ms >= 0)
            total += g_pl[i].len_ms / 1000;
        else
            unknown = 1;
    }
    snprintf(buf, sizeof(buf), "%d item%s  %d:%02d:%02d%s", g_pl_count, g_pl_count == 1 ? "" : "s",
             total / 3600, (total / 60) % 60, total % 60, unknown ? "+" : "");
    SetRect(&r, 260, g_rc[C_PL_ADD].top, WIN_W - 8, g_rc[C_PL_ADD].bottom);
    text_in(dc, &r, buf, COL_TXT_DIM, DT_RIGHT);
}

static void paint(HDC wdc)
{
    HDC dc;
    if (!g_mem || g_bw != WIN_W || g_bh != g_win_h)
    {
        if (g_mem)
        {
            SelectObject(g_mem, g_bmp_old);
            DeleteObject(g_bmp);
            DeleteDC(g_mem);
        }
        g_mem = CreateCompatibleDC(wdc);
        g_bmp = CreateCompatibleBitmap(wdc, WIN_W, g_win_h);
        g_bmp_old = (HBITMAP)SelectObject(g_mem, g_bmp);
        g_bw = WIN_W;
        g_bh = g_win_h;
        SetBkMode(g_mem, TRANSPARENT);
    }
    dc = g_mem;
    fill(dc, 0, 0, WIN_W, g_win_h, COL_BG);
    paint_titlebar(dc);
    if (!S.shade)
    {
        paint_main(dc);
        if (S.show_fx)
            paint_fx(dc);
        if (S.show_pl)
            paint_playlist(dc);
        {
            RECT all;
            SetRect(&all, 0, 0, WIN_W, g_win_h);
            bevel(dc, &all, TRUE);
        }
    }
    BitBlt(wdc, 0, 0, WIN_W, g_win_h, dc, 0, 0, SRCCOPY);
}

/* ------------------------------------------------------------------------- */
/* Periodic update                                                           */
/* ------------------------------------------------------------------------- */

static void tick(void)
{
    int i;
    BOOL active = g_playing && !g_paused && g_mixer && !g_exporting;

    if (g_exporting)
    {
        ui_invalidate();
        return;
    }

    /* Track end -> advance. Ignore the first moments after a start while the
     * engine spins up. */
    if (g_playing && GetTickCount() - g_start_tick > 400 && eng_is_done())
    {
        eng_stop();
        do_next(FALSE);
    }

    if (active && !g_is_audio && (S.vis == VIS_CHANNELS || S.show_fx))
    {
        float l[16], r[16];
        GM_GetRealtimeChannelLevels(l, r);
        for (i = 0; i < 16; ++i)
        {
            float lvl = g_ch_on[i] ? (l[i] + r[i]) * 0.5f : 0.0f;
            if (lvl > 1.0f)
                lvl = 1.0f;
            g_vu[i] = lvl > g_vu[i] ? lvl : g_vu[i] * 0.82f;
            if (g_vu[i] > g_vu_peak[i])
                g_vu_peak[i] = g_vu[i];
            else
                g_vu_peak[i] -= 0.015f;
            if (g_vu_peak[i] < 0.0f)
                g_vu_peak[i] = 0.0f;
        }
    }
    else
    {
        for (i = 0; i < 16; ++i)
        {
            g_vu[i] *= 0.7f;
            g_vu_peak[i] *= 0.9f;
        }
    }

    if (active && (S.vis == VIS_SCOPE || g_is_audio))
    {
        int16_t out = 0;
        if (BAEMixer_GetAudioSampleFrame(g_mixer, g_scope_l, g_scope_r, &out) == BAE_NO_ERROR)
        {
            int n = out / 2 + 1, k;
            double sl = 0, sr = 0;
            if (n > COUNTOF(g_scope_l))
                n = COUNTOF(g_scope_l);
            if (n < 2)
                n = 2;
            g_scope_n = n;
            for (k = 0; k < n; ++k)
            {
                sl += (double)g_scope_l[k] * g_scope_l[k];
                sr += (double)g_scope_r[k] * g_scope_r[k];
            }
            {
                /* RMS to 0..1 with some headroom so meters move visibly. */
                float L = (float)(sqrt(sl / n) / 32768.0 * 2.8), Rr = (float)(sqrt(sr / n) / 32768.0 * 2.8);
                if (L > 1) L = 1;
                if (Rr > 1) Rr = 1;
                g_out_l = L > g_out_l ? L : g_out_l * 0.8f;
                g_out_r = Rr > g_out_r ? Rr : g_out_r * 0.8f;
            }
        }
    }
    else
    {
        g_out_l *= 0.7f;
        g_out_r *= 0.7f;
    }

    if (GetTickCount() > g_marquee_pause)
        g_marquee_x++;
    ui_invalidate();
}

/* ------------------------------------------------------------------------- */
/* Menus and commands                                                        */
/* ------------------------------------------------------------------------- */

/* Picking a mode switches to the rate, interpolation, velocity curve and
 * reverb that mode is meant to be heard with; all stay user-adjustable. */
static void set_mode(int mode)
{
    BAEReverbType rv;
    BAERate rate;
    BAETerpMode terp;
    int16_t curve;
    int old_rate = g_eff_rate, old_terp = g_eff_terp;

    if (mode != BAE_ENGINE_MODE_STANDARD && !BAE_IsEngineModeAvailable((BAEEngineMode)mode))
    {
        set_status("%s mode is not in this build", kModeNames[mode]);
        return;
    }
    S.mode = mode;
    S.mode_poly = mode == BAE_ENGINE_MODE_STANDARD ? 0 : BAE_GetEngineModeDefaultPolyphony((BAEEngineMode)mode);
    if (BAE_GetEngineModeDefaults((BAEEngineMode)mode, &rate, &terp, &curve))
    {
        S.rate = (int)rate;
        S.terp = clampi((int)terp, 0, 3);
        S.curve = clampi((int)curve, 0, COUNTOF(kCurveNames) - 1);
    }
    if (BAE_GetEngineModeDefaultReverb((BAEEngineMode)mode, &rv))
        S.reverb = clampi((int)rv, 1, REVERB_COUNT);
    eng_compute_effective();
    if (g_eff_rate != old_rate || g_eff_terp != old_terp)
        eng_reopen(); /* applies mode, curve and reverb on reopen */
    else
    {
        eng_apply_mode();
        BAE_SetDefaultVelocityCurve(g_eff_curve);
        if (g_song)
            BAESong_SetVelocityCurve(g_song, g_eff_curve);
        eng_apply_reverb();
    }
    if (mode_poly_now() > 0)
        set_status("%s mode: %d Hz, %s, %s, %d voices", kModeNames[mode], g_eff_rate, kTerpNames[g_eff_terp],
                   kCurveNames[g_eff_curve], mode_poly_now());
    else
        set_status("%s mode: %d Hz, %s, %s", kModeNames[mode], g_eff_rate, kTerpNames[g_eff_terp],
                   kCurveNames[g_eff_curve]);
}

/* "Max Voices" submenu, appended to an engine mode menu. */
static void append_max_voices(HMENU m)
{
    HMENU sub = CreatePopupMenu();
    int cur = mode_poly_now();
    UINT dis = S.mode == BAE_ENGINE_MODE_STANDARD ? MF_GRAYED : 0;
    char buf[24];
    int i;

    for (i = 0; i < (int)COUNTOF(kMaxVoices); ++i)
    {
        snprintf(buf, sizeof(buf), "%d", kMaxVoices[i]);
        AppendMenuA(sub, MF_STRING | (cur == kMaxVoices[i] ? MF_CHECKED : 0), IDM_MAXV_BASE + i, buf);
    }
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_POPUP | dis, (UINT_PTR)sub, dis ? "Max &Voices (no limit)" : "Max &Voices");
}

static void set_max_voices(int voices)
{
    if (S.mode == BAE_ENGINE_MODE_STANDARD)
        return;
    S.mode_poly = voices;
    BAE_SetEngineModePolyphony((int16_t)voices);
    set_status("%s max voices: %d", kModeNames[S.mode], voices);
}

static void set_reverb(int type)
{
    S.reverb = clampi(type, 1, REVERB_COUNT);
    eng_apply_reverb();
    set_status("Reverb: %s", kReverbNames[S.reverb - 1]);
}

static void toggle_channel(int ch, BOOL solo)
{
    int i, on = 0;
    if (solo)
    {
        for (i = 0; i < 16; ++i)
            on += g_ch_on[i] ? 1 : 0;
        if (on == 1 && g_ch_on[ch])
            for (i = 0; i < 16; ++i)
                g_ch_on[i] = TRUE;
        else
            for (i = 0; i < 16; ++i)
                g_ch_on[i] = (i == ch);
    }
    else
        g_ch_on[ch] = !g_ch_on[ch];
    eng_apply_mutes();
}

static HMENU build_menu(void)
{
    HMENU m = CreatePopupMenu(), sub, out, sub2;
    int i;
    char buf[128];

    AppendMenuA(m, MF_STRING, IDM_OPEN, "&Open File(s)...\tL");
    AppendMenuA(m, MF_STRING, IDM_OPEN_DIR, "Open &Folder...\tShift+L");
    AppendMenuA(m, MF_STRING, IDM_ADD_FILES, "&Add to Playlist...");
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);

    sub = CreatePopupMenu();
    AppendMenuA(sub, MF_STRING | (g_playing && !g_paused ? MF_CHECKED : 0), IDM_PLAY, "&Play\tX");
    AppendMenuA(sub, MF_STRING | (g_paused ? MF_CHECKED : 0), IDM_PAUSE, "P&ause\tC");
    AppendMenuA(sub, MF_STRING, IDM_STOP, "&Stop\tV");
    AppendMenuA(sub, MF_STRING, IDM_PREV, "Pre&vious\tZ");
    AppendMenuA(sub, MF_STRING, IDM_NEXT, "&Next\tB");
    AppendMenuA(sub, MF_STRING, IDM_BACK5, "Back 5 s\tLeft");
    AppendMenuA(sub, MF_STRING, IDM_FWD5, "Forward 5 s\tRight");
    AppendMenuA(sub, MF_SEPARATOR, 0, NULL);
    AppendMenuA(sub, MF_STRING | (S.repeat == REPEAT_OFF ? MF_CHECKED : 0), IDM_REPEAT_OFF, "Repeat Off");
    AppendMenuA(sub, MF_STRING | (S.repeat == REPEAT_ALL ? MF_CHECKED : 0), IDM_REPEAT_ALL, "Repeat Playlist");
    AppendMenuA(sub, MF_STRING | (S.repeat == REPEAT_ONE ? MF_CHECKED : 0), IDM_REPEAT_ONE, "Repeat Track (loop)\tR");
    AppendMenuA(sub, MF_STRING | (S.shuffle ? MF_CHECKED : 0), IDM_SHUFFLE, "S&huffle\tS");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sub, "&Playback");

    sub = CreatePopupMenu();
    AppendMenuA(sub, MF_STRING, IDM_PL_LOAD, "&Load Playlist...");
    AppendMenuA(sub, MF_STRING, IDM_PL_SAVE, "&Save Playlist...");
    AppendMenuA(sub, MF_STRING, IDM_ADD_DIR, "Add &Folder...");
    AppendMenuA(sub, MF_STRING | (g_pl_sel >= 0 ? 0 : MF_GRAYED), IDM_PL_REMOVE, "&Remove Selected\tDel");
    AppendMenuA(sub, MF_STRING, IDM_PL_SORT, "S&ort by Title");
    AppendMenuA(sub, MF_STRING, IDM_PL_CLEAR, "&Clear");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sub, "Play&list");

    sub = CreatePopupMenu();
    AppendMenuA(sub, MF_STRING, IDM_BANK_LOAD, "&Load Bank (HSB/SF2/DLS)...\tCtrl+B");
#if _BUILT_IN_PATCHES == TRUE
    AppendMenuA(sub, MF_STRING | (strcmp(S.bank, BUILTIN_BANK) == 0 ? MF_CHECKED : 0), IDM_BANK_BUILTIN, "Use &Built-in Bank");
#endif
    AppendMenuA(sub, MF_STRING | (S.bank[0] ? 0 : MF_CHECKED), IDM_BANK_DEFAULT, "&Default (patches.* next to EXE)");
    AppendMenuA(sub, MF_SEPARATOR, 0, NULL);
    AppendMenuA(sub, MF_STRING | (S.embedded ? MF_CHECKED : 0), IDM_EMBED, "Use &Embedded Banks (RMI/XMF)");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sub, "&Bank");

    sub = CreatePopupMenu();
    for (i = 0; i < REVERB_COUNT; ++i)
        AppendMenuA(sub, MF_STRING | (S.reverb == i + 1 ? MF_CHECKED : 0), IDM_REVERB_BASE + i + 1, kReverbNames[i]);
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sub, "&Reverb");

    sub = CreatePopupMenu();
    for (i = 0; i < 3; ++i)
    {
        BOOL avail = i == 0 || BAE_IsEngineModeAvailable((BAEEngineMode)i);
        AppendMenuA(sub, MF_STRING | (S.mode == i ? MF_CHECKED : 0) | (avail ? 0 : MF_GRAYED), IDM_MODE_BASE + i, kModeNames[i]);
    }
    append_max_voices(sub);
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sub, "Engine &Mode");

    out = CreatePopupMenu();
    sub2 = CreatePopupMenu();
    for (i = 0; i < COUNTOF(kRates); ++i)
    {
        snprintf(buf, sizeof(buf), "%d Hz", kRates[i]);
        AppendMenuA(sub2, MF_STRING | (g_eff_rate == kRates[i] ? MF_CHECKED : 0), IDM_RATE_BASE + i, buf);
    }
    AppendMenuA(out, MF_POPUP, (UINT_PTR)sub2, "Sample &Rate");
    sub2 = CreatePopupMenu();
    for (i = 0; i < 4; ++i)
        AppendMenuA(sub2, MF_STRING | (g_eff_terp == i ? MF_CHECKED : 0), IDM_TERP_BASE + i, kTerpNames[i]);
    AppendMenuA(out, MF_POPUP, (UINT_PTR)sub2, "&Interpolation");
    sub2 = CreatePopupMenu();
    for (i = 0; i < COUNTOF(kVoices); ++i)
    {
        snprintf(buf, sizeof(buf), "%d voices", kVoices[i]);
        AppendMenuA(sub2, MF_STRING | (S.voices == kVoices[i] ? MF_CHECKED : 0), IDM_VOICES_BASE + i, buf);
    }
    AppendMenuA(out, MF_POPUP, (UINT_PTR)sub2, "&Polyphony");
    sub2 = CreatePopupMenu();
    for (i = 0; i < COUNTOF(kCurveNames); ++i)
        AppendMenuA(sub2, MF_STRING | (g_eff_curve == i ? MF_CHECKED : 0), IDM_CURVE_BASE + i, kCurveNames[i]);
    AppendMenuA(out, MF_POPUP, (UINT_PTR)sub2, "&Velocity Curve");
    sub2 = CreatePopupMenu();
    {
        int32_t n = 0, cur = -1;
        if (g_mixer)
        {
            BAEMixer_GetMaxDeviceCount(g_mixer, &n);
            BAEMixer_GetCurrentDevice(g_mixer, NULL, &cur);
        }
        for (i = 0; i < n && i < 16; ++i)
        {
            char name[96];
            name[0] = '\0';
            BAEMixer_GetDeviceName(g_mixer, i, name, sizeof(name));
            AppendMenuA(sub2, MF_STRING | (cur == i ? MF_CHECKED : 0), IDM_DEVICE_BASE + i, name[0] ? name : "Device");
        }
        if (!n)
            AppendMenuA(sub2, MF_STRING | MF_GRAYED, 0, "(none)");
    }
    AppendMenuA(out, MF_POPUP, (UINT_PTR)sub2, "Output &Device");
    AppendMenuA(out, MF_SEPARATOR, 0, NULL);
    AppendMenuA(out, MF_STRING | (S.stereo ? MF_CHECKED : 0), IDM_STEREO, "&Stereo");
    AppendMenuA(out, MF_STRING | (S.chorus ? MF_CHECKED : 0), IDM_CHORUS, "Classic &Chorus");
    AppendMenuA(out, MF_STRING | (S.lfo ? MF_CHECKED : 0), IDM_LFO, "Classic &LFO");
#if SUPPORT_KARAOKE == TRUE
    AppendMenuA(out, MF_STRING | (S.karaoke ? MF_CHECKED : 0), IDM_KARAOKE, "&Karaoke Lyrics");
#endif
    AppendMenuA(out, MF_SEPARATOR, 0, NULL);
    AppendMenuA(out, MF_STRING, IDM_CH_ALL_ON, "&Unmute All Channels");
    AppendMenuA(out, MF_STRING, IDM_RESET_FX, "Reset &Tempo/Key");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)out, "&Options");

    sub = CreatePopupMenu();
    AppendMenuA(sub, MF_STRING | (S.show_fx ? MF_CHECKED : 0), IDM_VIEW_FX, "&FX / Channels\tF");
    AppendMenuA(sub, MF_STRING | (S.show_pl ? MF_CHECKED : 0), IDM_VIEW_PL, "&Playlist\tP");
    AppendMenuA(sub, MF_STRING | (S.shade ? MF_CHECKED : 0), IDM_VIEW_SHADE, "Window &Shade\tCtrl+W");
    AppendMenuA(sub, MF_STRING | (S.on_top ? MF_CHECKED : 0), IDM_VIEW_ONTOP, "Always on &Top\tCtrl+T");
    AppendMenuA(sub, MF_STRING | (S.remaining ? MF_CHECKED : 0), IDM_VIEW_REMAIN, "Time &Remaining\tT");
    AppendMenuA(sub, MF_SEPARATOR, 0, NULL);
    AppendMenuA(sub, MF_STRING | (S.vis == VIS_CHANNELS ? MF_CHECKED : 0), IDM_VIS_CH, "Visualizer: &Channel Meters");
    AppendMenuA(sub, MF_STRING | (S.vis == VIS_SCOPE ? MF_CHECKED : 0), IDM_VIS_SCOPE, "Visualizer: &Oscilloscope");
    AppendMenuA(sub, MF_STRING | (S.vis == VIS_OFF ? MF_CHECKED : 0), IDM_VIS_OFF, "Visualizer: O&ff");
    AppendMenuA(m, MF_POPUP, (UINT_PTR)sub, "&View");

    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING | (g_loaded && !g_is_audio ? 0 : MF_GRAYED), IDM_EXPORT, "&Export Song...\tCtrl+E");
    AppendMenuA(m, MF_STRING, IDM_ABOUT, "Abou&t...");
    AppendMenuA(m, MF_STRING, IDM_EXIT, "E&xit");
    return m;
}

static void show_menu(HMENU m, int x, int y)
{
    POINT p;
    int id;
    p.x = x;
    p.y = y;
    ClientToScreen(g_hwnd, &p);
    SetForegroundWindow(g_hwnd); /* so the menu closes when clicking away */
    id = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_LEFTALIGN, p.x, p.y, 0, g_hwnd, NULL);
    DestroyMenu(m);
    PostMessageA(g_hwnd, WM_NULL, 0, 0);
    if (id)
        cmd(id);
}

static void popup_reverbs(void)
{
    HMENU m = CreatePopupMenu();
    int i;
    for (i = 0; i < REVERB_COUNT; ++i)
        AppendMenuA(m, MF_STRING | (S.reverb == i + 1 ? MF_CHECKED : 0), IDM_REVERB_BASE + i + 1, kReverbNames[i]);
    show_menu(m, g_rc[C_REV_NAME].left, g_rc[C_REV_NAME].bottom);
}

static void popup_modes(void)
{
    HMENU m = CreatePopupMenu();
    int i;
    for (i = 0; i < 3; ++i)
    {
        BOOL avail = i == 0 || BAE_IsEngineModeAvailable((BAEEngineMode)i);
        AppendMenuA(m, MF_STRING | (S.mode == i ? MF_CHECKED : 0) | (avail ? 0 : MF_GRAYED), IDM_MODE_BASE + i, kModeNames[i]);
    }
    append_max_voices(m);
    show_menu(m, g_rc[C_MODE_NAME].left, g_rc[C_MODE_NAME].bottom);
}

static void open_and_play(void (*collect)(void))
{
    int before = g_pl_count;
    collect();
    if (g_pl_count > before)
        play_index(before);
    ui_invalidate();
}

static void collect_files(void)
{
    char filter[1600];
    build_open_filter(filter, sizeof(filter));
    open_files_dialog("Open", filter, TRUE, add_one);
}

static void collect_dir(void)
{
    char dir[MAX_PATH];
    dir[0] = '\0';
    if (browse_folder(dir, "Add all playable files in this folder (and subfolders):"))
    {
        pl_add_dir(dir, 0);
        xstrcpy(S.last_dir, dir, sizeof(S.last_dir));
    }
}

static void bank_picked(const char *p)
{
    char prev[MAX_PATH];
    xstrcpy(prev, S.bank, sizeof(prev));
    xstrcpy(S.bank, p, sizeof(S.bank));
    eng_reopen();
    if (strcmp(S.bank, p) == 0 && g_bank_name[0] && strcmp(g_bank_name, "(no bank)") != 0)
        set_status("Bank: %s", g_bank_name);
    else
        xstrcpy(S.bank, prev, sizeof(S.bank));
}

static void cmd(int id)
{
    if (g_exporting)
        return;
    if (id > IDM_REVERB_BASE && id <= IDM_REVERB_BASE + REVERB_COUNT)
    {
        set_reverb(id - IDM_REVERB_BASE);
        return;
    }
    if (id >= IDM_RATE_BASE && id < IDM_RATE_BASE + COUNTOF(kRates))
    {
        S.rate = kRates[id - IDM_RATE_BASE];
        eng_reopen();
        return;
    }
    if (id >= IDM_TERP_BASE && id < IDM_TERP_BASE + 4)
    {
        S.terp = id - IDM_TERP_BASE;
        eng_reopen();
        return;
    }
    if (id >= IDM_VOICES_BASE && id < IDM_VOICES_BASE + COUNTOF(kVoices))
    {
        S.voices = kVoices[id - IDM_VOICES_BASE];
        eng_reopen();
        return;
    }
    if (id >= IDM_CURVE_BASE && id < IDM_CURVE_BASE + COUNTOF(kCurveNames))
    {
        S.curve = id - IDM_CURVE_BASE;
        eng_compute_effective();
        BAE_SetDefaultVelocityCurve(g_eff_curve);
        if (g_song)
            BAESong_SetVelocityCurve(g_song, g_eff_curve);
        return;
    }
    if (id >= IDM_MAXV_BASE && id < IDM_MAXV_BASE + (int)COUNTOF(kMaxVoices))
    {
        set_max_voices(kMaxVoices[id - IDM_MAXV_BASE]);
        return;
    }
    if (id >= IDM_MODE_BASE && id < IDM_MODE_BASE + 3)
    {
        set_mode(id - IDM_MODE_BASE);
        return;
    }
    if (id >= IDM_DEVICE_BASE && id < IDM_DEVICE_BASE + 16)
    {
        BAEWinOSParameters parms;
        memset(&parms, 0, sizeof(parms));
        parms.windowHandle = (void *)g_hwnd;
        S.device = id - IDM_DEVICE_BASE;
        if (g_mixer)
            BAEMixer_SetCurrentDevice(g_mixer, S.device, &parms);
        return;
    }

    switch (id)
    {
    case IDM_OPEN:
    {
        /* Open replaces the playlist, like the classic players. */
        int before;
        char filter[1600];
        build_open_filter(filter, sizeof(filter));
        before = g_pl_count;
        if (open_files_dialog("Open", filter, TRUE, add_one) > 0 && g_pl_count > before)
        {
            /* Drop the old entries, keep the new ones. */
            while (before-- > 0)
                pl_remove(0);
            g_pl_top = 0;
            play_index(0);
        }
        break;
    }
    case IDM_OPEN_DIR:
    {
        char dir[MAX_PATH];
        dir[0] = '\0';
        if (browse_folder(dir, "Play all files in this folder (and subfolders):"))
        {
            eng_unload();
            pl_clear();
            pl_add_dir(dir, 0);
            xstrcpy(S.last_dir, dir, sizeof(S.last_dir));
            if (g_pl_count)
                play_index(0);
            else
                set_status("No playable files found");
        }
        break;
    }
    case IDM_ADD_FILES:
        collect_files();
        break;
    case IDM_ADD_DIR:
        collect_dir();
        break;
    case IDM_BANK_LOAD:
    {
        char filter[256];
        size_t n = 0;
#define PUTF(s) do { size_t l = strlen(s) + 1; memcpy(filter + n, s, l); n += l; } while (0)
        PUTF("Instrument banks");
        PUTF("*.hsb;*.zsb;*.sf2;*.sf3;*.dls");
        PUTF("All files (*.*)");
        PUTF("*.*");
        filter[n] = '\0';
#undef PUTF
        open_files_dialog("Load instrument bank", filter, FALSE, bank_picked);
        break;
    }
    case IDM_BANK_BUILTIN:
        xstrcpy(S.bank, BUILTIN_BANK, sizeof(S.bank));
        eng_reopen();
        break;
    case IDM_BANK_DEFAULT:
        S.bank[0] = '\0';
        eng_reopen();
        break;
    case IDM_EMBED:
        S.embedded = !S.embedded;
        set_status("Embedded banks %s (next song)", S.embedded ? "on" : "off");
        break;
    case IDM_EXPORT:
        do_export();
        break;
    case IDM_PLAY:
        do_play();
        break;
    case IDM_PAUSE:
        if (g_playing)
            eng_pause();
        else
            do_play();
        break;
    case IDM_STOP:
        eng_stop();
        break;
    case IDM_PREV:
        do_prev();
        break;
    case IDM_NEXT:
        do_next(TRUE);
        break;
    case IDM_BACK5:
        eng_seek_ms(eng_pos_ms() - 5000);
        break;
    case IDM_FWD5:
        eng_seek_ms(eng_pos_ms() + 5000);
        break;
    case IDM_REPEAT_OFF:
    case IDM_REPEAT_ALL:
    case IDM_REPEAT_ONE:
        S.repeat = id - IDM_REPEAT_OFF;
        eng_apply_loops();
        break;
    case IDM_SHUFFLE:
        S.shuffle = !S.shuffle;
        g_hist_len = 0;
        break;
    case IDM_VIEW_FX:
        S.show_fx = !S.show_fx;
        ui_resize();
        break;
    case IDM_VIEW_PL:
        S.show_pl = !S.show_pl;
        ui_resize();
        break;
    case IDM_VIEW_SHADE:
        S.shade = !S.shade;
        ui_resize();
        break;
    case IDM_VIEW_ONTOP:
        S.on_top = !S.on_top;
        SetWindowPos(g_hwnd, S.on_top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        break;
    case IDM_VIEW_REMAIN:
        S.remaining = !S.remaining;
        break;
    case IDM_VIS_CH:
    case IDM_VIS_SCOPE:
    case IDM_VIS_OFF:
        S.vis = id - IDM_VIS_CH;
        break;
    case IDM_STEREO:
        S.stereo = !S.stereo;
        eng_reopen();
        break;
    case IDM_CHORUS:
        S.chorus = !S.chorus;
        BAE_SetClassicChorus(S.chorus ? TRUE : FALSE);
        break;
    case IDM_LFO:
        S.lfo = !S.lfo;
        BAE_SetClassicLFO(S.lfo ? TRUE : FALSE);
        break;
    case IDM_KARAOKE:
        S.karaoke = !S.karaoke;
#if SUPPORT_KARAOKE == TRUE
        if (g_song)
            BAESong_SetLyricCallback(g_song, S.karaoke ? lyric_callback : NULL, NULL);
#endif
        lyric_reset();
        break;
    case IDM_CH_ALL_ON:
    {
        int i;
        for (i = 0; i < 16; ++i)
            g_ch_on[i] = TRUE;
        eng_apply_mutes();
        break;
    }
    case IDM_RESET_FX:
        S.tempo = 100;
        S.transpose = 0;
        eng_apply_tempo();
        eng_apply_transpose();
        break;
    case IDM_PL_LOAD:
    {
        static const char f[] = "Playlists (*.m3u, *.pls)\0*.m3u;*.pls\0All files (*.*)\0*.*\0";
        int before = g_pl_count;
        char file[MAX_PATH];
        OPENFILENAMEA ofn;
        file[0] = '\0';
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400A;
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = f;
        ofn.lpstrFile = file;
        ofn.nMaxFile = sizeof(file);
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
        if (GetOpenFileNameA(&ofn))
        {
            pl_load_m3u(file, TRUE);
            if (!g_loaded && g_pl_count > before)
                play_index(before);
        }
        break;
    }
    case IDM_PL_SAVE:
    {
        char file[MAX_PATH];
        OPENFILENAMEA ofn;
        xstrcpy(file, "playlist.m3u", sizeof(file));
        memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = OPENFILENAME_SIZE_VERSION_400A;
        ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = "M3U playlist (*.m3u)\0*.m3u\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = sizeof(file);
        ofn.lpstrDefExt = "m3u";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;
        if (GetSaveFileNameA(&ofn))
        {
            if (pl_save_m3u(file))
                set_status("Saved %s", path_base(file));
            else
                errorbox("Could not write %s.", file);
        }
        break;
    }
    case IDM_PL_CLEAR:
        pl_clear();
        break;
    case IDM_PL_SORT:
        pl_sort();
        break;
    case IDM_PL_REMOVE:
        pl_remove(g_pl_sel);
        break;
    case IDM_ABOUT:
    {
        char buf[600];
        snprintf(buf, sizeof(buf),
                 APP_NAME " - a compact NeoBAE player\n\n"
                 "NeoBAE %s\n%s\n\n"
                 "Keys: Z prev  X play  C pause  V stop  B next  L open\n"
                 "Left/Right seek  Up/Down volume  R repeat  S shuffle\n"
                 "F effects  P playlist  T time  [ ] tempo  - = key\n"
                 "Ctrl+W shade  Ctrl+B bank  Ctrl+E export\n\n"
                 "Right-click anywhere for the menu. Right-click a channel to solo it.\n\n"
                 "(C) zefie - LGPL-3.0",
                 BAE_GetVersion(), BAE_GetCurrentCPUArchitecture());
        MessageBoxA(g_hwnd, buf, "About " APP_NAME, MB_OK | MB_ICONINFORMATION);
        break;
    }
    case IDM_EXIT:
        PostMessageA(g_hwnd, WM_CLOSE, 0, 0);
        break;
    }
    ui_invalidate();
}

/* ------------------------------------------------------------------------- */
/* Mouse                                                                     */
/* ------------------------------------------------------------------------- */

static int hit(int x, int y)
{
    POINT p;
    int i;
    p.x = x;
    p.y = y;
    for (i = 1; i < C_COUNT; ++i)
        if (g_rc_on[i] && PtInRect(&g_rc[i], p))
            return i;
    return C_NONE;
}

static int seek_ms_at(int x)
{
    RECT r = g_rc[C_SEEK];
    double f = (double)(x - r.left - 7) / (double)(r.right - r.left - 14);
    if (f < 0) f = 0;
    if (f > 1) f = 1;
    return (int)(f * g_len_ms);
}

static int list_row_at(int y)
{
    int row = (y - g_rc[C_PL_LIST].top) / PL_ROW_H;
    int idx = g_pl_top + row;
    return (row >= 0 && row < PL_ROWS && idx < g_pl_count) ? idx : -1;
}

static void scroll_to(int y)
{
    RECT sb = g_rc[C_PL_SCROLL];
    int h = sb.bottom - sb.top, th, range;
    if (g_pl_count <= PL_ROWS)
        return;
    th = h * PL_ROWS / g_pl_count;
    if (th < 10)
        th = 10;
    range = h - th;
    if (range <= 0)
        return;
    g_pl_top = clampi((y - g_scroll_grab - sb.top) * (g_pl_count - PL_ROWS) / range, 0, g_pl_count - PL_ROWS);
}

/* Live drag feedback for sliders. */
static void drag_update(int id, int x, int y)
{
    switch (id)
    {
    case C_SEEK:
        if (g_loaded && g_len_ms > 0)
        {
            char a[16], b[16];
            g_drag_ms = seek_ms_at(x);
            fmt_time(a, sizeof(a), g_drag_ms);
            fmt_time(b, sizeof(b), g_len_ms);
            set_status("SEEK TO %s / %s", a, b);
        }
        break;
    case C_VOL:
        S.volume = (int)(slider_frac(C_VOL, x) * 100.0 + 0.5);
        eng_apply_volume();
        set_status("VOLUME %d%%", S.volume);
        break;
    case C_TEMPO:
    {
        int t = 25 + (int)(slider_frac(C_TEMPO, x) * 175.0 + 0.5);
        if (t > 95 && t < 105)
            t = 100; /* detent at normal speed */
        S.tempo = clampi(t, 25, 200);
        eng_apply_tempo();
        break;
    }
    case C_PL_SCROLL:
        scroll_to(y);
        break;
    case C_PL_LIST:
        if (g_drag_row >= 0)
        {
            int to = list_row_at(y);
            if (y < g_rc[C_PL_LIST].top && g_pl_top > 0)
                to = g_pl_top - 1;
            else if (y >= g_rc[C_PL_LIST].bottom && g_pl_top + PL_ROWS < g_pl_count)
                to = g_pl_top + PL_ROWS;
            /* Drag to reorder: move the selected row one step at a time. */
            while (to >= 0 && to != g_drag_row)
            {
                int step = to > g_drag_row ? 1 : -1;
                pl_swap(g_drag_row, g_drag_row + step);
                g_drag_row += step;
                g_pl_sel = g_drag_row;
            }
            pl_ensure_visible(g_drag_row);
        }
        break;
    }
}

static void click(int id, int x, int y)
{
    (void)y;
    if (id >= C_CH0 && id <= C_CH15)
    {
        toggle_channel(id - C_CH0, FALSE);
        return;
    }
    switch (id)
    {
    case C_MENU: show_menu(build_menu(), g_rc[C_MENU].left, g_rc[C_MENU].bottom); break;
    case C_MIN: ShowWindow(g_hwnd, SW_MINIMIZE); break;
    case C_SHADE: cmd(IDM_VIEW_SHADE); break;
    case C_CLOSE: PostMessageA(g_hwnd, WM_CLOSE, 0, 0); break;
    case C_TIME: S.remaining = !S.remaining; break;
    case C_VIS: S.vis = (S.vis + 1) % 3; break;
    case C_SEEK:
        if (g_drag_ms >= 0)
            eng_seek_ms(g_drag_ms);
        break;
    case C_PREV: do_prev(); break;
    case C_PLAY: do_play(); break;
    case C_PAUSE: cmd(IDM_PAUSE); break;
    case C_STOP: eng_stop(); break;
    case C_NEXT: do_next(TRUE); break;
    case C_OPEN: cmd(IDM_OPEN); break;
    case C_SHUF: cmd(IDM_SHUFFLE); break;
    case C_REP:
        S.repeat = (S.repeat + 1) % 3;
        eng_apply_loops();
        set_status("%s", S.repeat == REPEAT_OFF ? "Repeat off" : S.repeat == REPEAT_ALL ? "Repeat playlist" : "Repeat track");
        break;
    case C_BANK: cmd(IDM_BANK_LOAD); break;
    case C_EXPORT: cmd(IDM_EXPORT); break;
    case C_FX: cmd(IDM_VIEW_FX); break;
    case C_PL: cmd(IDM_VIEW_PL); break;
    case C_KEY_DN:
        S.transpose = clampi(S.transpose - 1, -24, 24);
        eng_apply_transpose();
        break;
    case C_KEY_UP:
        S.transpose = clampi(S.transpose + 1, -24, 24);
        eng_apply_transpose();
        break;
    case C_KEY_VAL:
        S.transpose = 0;
        eng_apply_transpose();
        break;
    case C_REV_PREV: set_reverb(S.reverb > 1 ? S.reverb - 1 : REVERB_COUNT); break;
    case C_REV_NEXT: set_reverb(S.reverb < REVERB_COUNT ? S.reverb + 1 : 1); break;
    case C_REV_NAME: popup_reverbs(); break;
    case C_MODE_PREV: set_mode((S.mode + 2) % 3); break;
    case C_MODE_NEXT: set_mode((S.mode + 1) % 3); break;
    case C_MODE_NAME: popup_modes(); break;
    case C_CHORUS: cmd(IDM_CHORUS); break;
    case C_LFO: cmd(IDM_LFO); break;
    case C_KARAOKE: cmd(IDM_KARAOKE); break;
    case C_EMBED: cmd(IDM_EMBED); break;
    case C_PL_ADD: collect_files(); break;
    case C_PL_ADDDIR: collect_dir(); break;
    case C_PL_REM: pl_remove(g_pl_sel); break;
    case C_PL_CLR: pl_clear(); break;
    case C_PL_LOAD: cmd(IDM_PL_LOAD); break;
    case C_PL_SAVE: cmd(IDM_PL_SAVE); break;
    }
    (void)x;
}

static void on_lbutton_down(int x, int y, BOOL dbl)
{
    int id = hit(x, y);
    if (g_exporting)
        return;
    g_list_focus = (id == C_PL_LIST || id == C_PL_SCROLL || (id >= C_PL_ADD && id <= C_PL_SAVE));
    if (!id)
        return;

    if (id == C_PL_LIST)
    {
        int idx = list_row_at(y);
        if (dbl && idx >= 0)
        {
            play_index(idx);
            return;
        }
        g_pl_sel = idx;
        g_drag_row = idx;
    }
    else if (id == C_PL_SCROLL && g_pl_count > PL_ROWS)
    {
        RECT sb = g_rc[C_PL_SCROLL];
        int h = sb.bottom - sb.top, th = h * PL_ROWS / g_pl_count, ty;
        if (th < 10)
            th = 10;
        ty = sb.top + (h - th) * g_pl_top / (g_pl_count - PL_ROWS);
        /* Grab the thumb where it was clicked; clicking the track centers it. */
        g_scroll_grab = (y >= ty && y < ty + th) ? y - ty : th / 2;
    }
    else if (id == C_TEMPO && dbl)
    {
        S.tempo = 100;
        eng_apply_tempo();
        return;
    }

    g_pressed = id;
    g_press_in = TRUE;
    SetCapture(g_hwnd);
    if (id == C_SEEK || id == C_VOL || id == C_TEMPO || id == C_PL_SCROLL)
        drag_update(id, x, y);
    ui_invalidate();
}

static void on_mouse_move(int x, int y)
{
    POINT p;
    if (!g_pressed)
        return;
    p.x = x;
    p.y = y;
    g_press_in = PtInRect(&g_rc[g_pressed], p);
    if (g_pressed == C_SEEK || g_pressed == C_VOL || g_pressed == C_TEMPO ||
        g_pressed == C_PL_SCROLL || g_pressed == C_PL_LIST)
        drag_update(g_pressed, x, y);
    ui_invalidate();
}

static void on_lbutton_up(int x, int y)
{
    int id = g_pressed;
    BOOL slider_drag = id == C_SEEK || id == C_VOL || id == C_TEMPO || id == C_PL_SCROLL || id == C_PL_LIST;
    g_pressed = 0;
    ReleaseCapture();
    /* Sliders commit wherever the button is released. */
    if (id && (g_press_in || slider_drag))
        click(id, x, y);
    g_drag_ms = -1;
    g_drag_row = -1;
    ui_invalidate();
}

static void on_rbutton(int x, int y)
{
    int id = hit(x, y);
    if (g_exporting)
        return;
    if (id >= C_CH0 && id <= C_CH15)
        toggle_channel(id - C_CH0, TRUE);
    else if (id == C_TEMPO)
    {
        S.tempo = 100;
        eng_apply_tempo();
    }
    else if (id == C_REV_NAME)
        popup_reverbs();
    else if (id == C_MODE_NAME)
        popup_modes();
    else if (id == C_PL_LIST)
    {
        int idx = list_row_at(y);
        HMENU m = CreatePopupMenu();
        if (idx >= 0)
            g_pl_sel = idx;
        g_list_focus = TRUE;
        AppendMenuA(m, MF_STRING | (idx >= 0 ? 0 : MF_GRAYED), IDM_PLAY + 1000, "&Play");
        AppendMenuA(m, MF_STRING | (idx >= 0 ? 0 : MF_GRAYED), IDM_PL_REMOVE, "&Remove");
        AppendMenuA(m, MF_SEPARATOR, 0, NULL);
        AppendMenuA(m, MF_STRING, IDM_ADD_FILES, "Add &Files...");
        AppendMenuA(m, MF_STRING, IDM_ADD_DIR, "Add F&older...");
        AppendMenuA(m, MF_STRING, IDM_PL_SORT, "&Sort by Title");
        AppendMenuA(m, MF_STRING, IDM_PL_SAVE, "Sa&ve Playlist...");
        AppendMenuA(m, MF_STRING, IDM_PL_CLEAR, "&Clear");
        ui_invalidate();
        {
            POINT p;
            int c;
            p.x = x;
            p.y = y;
            ClientToScreen(g_hwnd, &p);
            SetForegroundWindow(g_hwnd);
            c = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, g_hwnd, NULL);
            DestroyMenu(m);
            PostMessageA(g_hwnd, WM_NULL, 0, 0);
            if (c == IDM_PLAY + 1000)
                play_index(g_pl_sel);
            else if (c)
                cmd(c);
        }
    }
    else
        show_menu(build_menu(), x, y);
    ui_invalidate();
}

/* ------------------------------------------------------------------------- */
/* Keyboard                                                                  */
/* ------------------------------------------------------------------------- */

static void on_key(WPARAM vk)
{
    BOOL ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;

    if (g_exporting)
    {
        if (vk == VK_ESCAPE)
            g_export_cancel = TRUE;
        return;
    }
    if (ctrl)
    {
        switch (vk)
        {
        case 'W': cmd(IDM_VIEW_SHADE); return;
        case 'T': cmd(IDM_VIEW_ONTOP); return;
        case 'B': cmd(IDM_BANK_LOAD); return;
        case 'E': cmd(IDM_EXPORT); return;
        case 'O': cmd(IDM_OPEN); return;
        case 'S': cmd(IDM_PL_SAVE); return;
        }
        return;
    }

    if (g_list_focus && S.show_pl && g_pl_count)
    {
        int sel = g_pl_sel < 0 ? 0 : g_pl_sel;
        switch (vk)
        {
        case VK_UP: g_pl_sel = clampi(sel - 1, 0, g_pl_count - 1); pl_ensure_visible(g_pl_sel); ui_invalidate(); return;
        case VK_DOWN: g_pl_sel = clampi(sel + 1, 0, g_pl_count - 1); pl_ensure_visible(g_pl_sel); ui_invalidate(); return;
        case VK_PRIOR: g_pl_sel = clampi(sel - PL_ROWS, 0, g_pl_count - 1); pl_ensure_visible(g_pl_sel); ui_invalidate(); return;
        case VK_NEXT: g_pl_sel = clampi(sel + PL_ROWS, 0, g_pl_count - 1); pl_ensure_visible(g_pl_sel); ui_invalidate(); return;
        case VK_HOME: g_pl_sel = 0; pl_ensure_visible(0); ui_invalidate(); return;
        case VK_END: g_pl_sel = g_pl_count - 1; pl_ensure_visible(g_pl_sel); ui_invalidate(); return;
        case VK_RETURN: play_index(sel); return;
        case VK_DELETE: pl_remove(g_pl_sel); ui_invalidate(); return;
        }
    }

    switch (vk)
    {
    case 'Z': cmd(IDM_PREV); break;
    case 'X': cmd(IDM_PLAY); break;
    case 'C': cmd(IDM_PAUSE); break;
    case 'V': cmd(IDM_STOP); break;
    case 'B': cmd(IDM_NEXT); break;
    case 'L': cmd(shift ? IDM_OPEN_DIR : IDM_OPEN); break;
    case 'R': S.repeat = (S.repeat + 1) % 3; eng_apply_loops(); ui_invalidate(); break;
    case 'S': cmd(IDM_SHUFFLE); break;
    case 'F': cmd(IDM_VIEW_FX); break;
    case 'P': cmd(IDM_VIEW_PL); break;
    case 'T': cmd(IDM_VIEW_REMAIN); break;
    case VK_LEFT: cmd(IDM_BACK5); break;
    case VK_RIGHT: cmd(IDM_FWD5); break;
    case VK_UP:
    case VK_DOWN:
        S.volume = clampi(S.volume + (vk == VK_UP ? 5 : -5), 0, 100);
        eng_apply_volume();
        set_status("VOLUME %d%%", S.volume);
        break;
    case VK_OEM_4: /* [ */
    case VK_OEM_6: /* ] */
        S.tempo = clampi(S.tempo + (vk == VK_OEM_6 ? 5 : -5), 25, 200);
        eng_apply_tempo();
        set_status("TEMPO %d%%", S.tempo);
        break;
    case VK_OEM_MINUS:
    case VK_OEM_PLUS:
    case VK_SUBTRACT:
    case VK_ADD:
        S.transpose = clampi(S.transpose + ((vk == VK_OEM_PLUS || vk == VK_ADD) ? 1 : -1), -24, 24);
        eng_apply_transpose();
        set_status("KEY %+d", S.transpose);
        break;
    case VK_DELETE:
        pl_remove(g_pl_sel);
        ui_invalidate();
        break;
    }
}

/* ------------------------------------------------------------------------- */
/* Window procedure                                                          */
/* ------------------------------------------------------------------------- */

static void handle_drop(HDROP drop)
{
    char path[MAX_PATH];
    UINT n = DragQueryFileA(drop, 0xFFFFFFFF, NULL, 0), i;
    int before = g_pl_count;
    for (i = 0; i < n; ++i)
        if (DragQueryFileA(drop, i, path, sizeof(path)))
            pl_add_any(path);
    DragFinish(drop);
    if (g_pl_count > before && !(g_playing && !g_paused))
        play_index(before);
    ui_invalidate();
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
        DragAcceptFiles(hwnd, TRUE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        paint(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_TIMER:
        if (!IsIconic(hwnd))
            tick();
        else if (!g_exporting && g_playing && GetTickCount() - g_start_tick > 400 && eng_is_done())
        {
            eng_stop();
            do_next(FALSE);
        }
        return 0;
    case WM_NCHITTEST:
    {
        LRESULT h = DefWindowProcA(hwnd, msg, wp, lp);
        if (h == HTCLIENT)
        {
            POINT p;
            p.x = GET_X_LPARAM(lp);
            p.y = GET_Y_LPARAM(lp);
            ScreenToClient(hwnd, &p);
            if (p.y < TITLE_H && !hit(p.x, p.y))
                return HTCAPTION;
        }
        return h;
    }
    case WM_NCLBUTTONDBLCLK:
        if (wp == HTCAPTION)
        {
            cmd(IDM_VIEW_SHADE);
            return 0;
        }
        break;
    case WM_NCRBUTTONUP:
        if (wp == HTCAPTION)
        {
            POINT p;
            p.x = GET_X_LPARAM(lp);
            p.y = GET_Y_LPARAM(lp);
            ScreenToClient(hwnd, &p);
            on_rbutton(p.x, p.y);
            return 0;
        }
        break;
    case WM_LBUTTONDOWN:
        on_lbutton_down(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), FALSE);
        return 0;
    case WM_LBUTTONDBLCLK:
        on_lbutton_down(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), TRUE);
        return 0;
    case WM_MOUSEMOVE:
        on_mouse_move(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_LBUTTONUP:
        if (g_pressed)
            on_lbutton_up(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_CAPTURECHANGED:
        if (g_pressed && (HWND)lp != hwnd)
        {
            g_pressed = 0;
            g_drag_ms = -1;
            g_drag_row = -1;
            ui_invalidate();
        }
        return 0;
    case WM_RBUTTONUP:
        on_rbutton(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_MOUSEWHEEL:
    {
        POINT p;
        int delta = (short)HIWORD(wp);
        p.x = GET_X_LPARAM(lp);
        p.y = GET_Y_LPARAM(lp);
        ScreenToClient(hwnd, &p);
        if (g_exporting)
            return 0;
        if (S.show_pl && !S.shade && (hit(p.x, p.y) == C_PL_LIST || hit(p.x, p.y) == C_PL_SCROLL))
            g_pl_top = clampi(g_pl_top - delta / WHEEL_DELTA * 3, 0, g_pl_count > PL_ROWS ? g_pl_count - PL_ROWS : 0);
        else
        {
            S.volume = clampi(S.volume + (delta > 0 ? 4 : -4), 0, 100);
            eng_apply_volume();
            set_status("VOLUME %d%%", S.volume);
        }
        ui_invalidate();
        return 0;
    }
    case WM_KEYDOWN:
        on_key(wp);
        return 0;
    case WM_SYSKEYDOWN:
        break;
    case WM_DROPFILES:
        if (!g_exporting)
            handle_drop((HDROP)wp);
        else
            DragFinish((HDROP)wp);
        return 0;
    case WM_ACTIVATE:
        ui_invalidate();
        break;
    case WM_WINDOWPOSCHANGING:
    {
        /* Snap to the work area edges, like the classic skinned players. */
        WINDOWPOS *wpos = (WINDOWPOS *)lp;
        RECT wa;
        if (!(wpos->flags & SWP_NOMOVE) && SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0))
        {
            const int snap = 10;
            int w = WIN_W, h = g_win_h;
            if (abs(wpos->x - wa.left) < snap) wpos->x = wa.left;
            if (abs(wpos->y - wa.top) < snap) wpos->y = wa.top;
            if (abs(wpos->x + w - wa.right) < snap) wpos->x = wa.right - w;
            if (abs(wpos->y + h - wa.bottom) < snap) wpos->y = wa.bottom - h;
        }
        break;
    }
    case WM_MOVE:
        if (!IsIconic(hwnd))
        {
            RECT r;
            GetWindowRect(hwnd, &r);
            S.win_x = r.left;
            S.win_y = r.top;
        }
        break;
    case WM_CLOSE:
        if (g_exporting)
        {
            g_export_cancel = TRUE;
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------------- */
/* Entry point                                                               */
/* ------------------------------------------------------------------------- */

static void init_paths(void)
{
    char exe[MAX_PATH];
    char *dot;
    GetModuleFileNameA(NULL, exe, sizeof(exe));
    path_dir(exe, g_exe_dir, sizeof(g_exe_dir));
    xstrcpy(g_ini_path, exe, sizeof(g_ini_path));
    dot = strrchr(g_ini_path, '.');
    if (dot && dot > path_base(g_ini_path))
        *dot = '\0';
    xstrcpy(g_m3u_path, g_ini_path, sizeof(g_m3u_path));
    strncat(g_ini_path, ".ini", sizeof(g_ini_path) - strlen(g_ini_path) - 1);
    strncat(g_m3u_path, ".m3u", sizeof(g_m3u_path) - strlen(g_m3u_path) - 1);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show)
{
    WNDCLASSA wc;
    MSG msg;
    int i, x, y, first_arg_entry = -1;
    (void)prev;
    (void)cmdline;

    g_inst = inst;
    InitializeCriticalSection(&g_lyr_cs);
    CoInitialize(NULL);
    srand((unsigned)GetTickCount());
    init_paths();
    settings_load();
    for (i = 0; i < 16; ++i)
        g_ch_on[i] = TRUE;

    memset(&wc, 0, sizeof(wc));
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconA(inst, MAKEINTRESOURCEA(101));
    if (!wc.hIcon)
        wc.hIcon = LoadIconA(NULL, (LPCSTR)IDI_APPLICATION);
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.lpszClassName = APP_CLASS;
    if (!RegisterClassA(&wc))
        return 1;

    /* Bitmap fonts present on every Windows since 95. */
    g_font = CreateFontA(-11, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                         CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "MS Sans Serif");
    g_font_small = CreateFontA(-9, 0, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_SWISS, "Small Fonts");

    ui_relayout();
    x = S.win_x;
    y = S.win_y;
    {
        /* Ignore a saved position that is now off screen. */
        int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
        if (x == CW_USEDEFAULT || x < -WIN_W + 40 || x > sw - 40 || y < 0 || y > sh - TITLE_H)
        {
            x = (sw - WIN_W) / 2;
            y = (sh - g_win_h) / 3;
            if (y < 0)
                y = 0;
        }
    }
    g_hwnd = CreateWindowExA(S.on_top ? WS_EX_TOPMOST : 0, APP_CLASS, APP_NAME,
                             WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN,
                             x, y, WIN_W, g_win_h, NULL, NULL, inst, NULL);
    if (!g_hwnd)
        return 1;

    if (!eng_open())
        errorbox("Could not open the audio device.\n\nPlayback is disabled; try another rate or device in Options > Output.");

    /* Restore the last session's playlist, then add command-line files. */
    pl_load_m3u(g_m3u_path, FALSE);
    for (i = 1; i < __argc; ++i)
    {
        int before = g_pl_count;
        pl_add_any(__argv[i]);
        if (first_arg_entry < 0 && g_pl_count > before)
            first_arg_entry = before;
    }
    if (first_arg_entry >= 0)
    {
        /* Files given on the command line replace the restored list. */
        int k;
        for (k = 0; k < first_arg_entry; ++k)
            pl_remove(0);
        g_pl_top = 0;
    }

    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);
    SetTimer(g_hwnd, 1, TIMER_MS, NULL);
    if (first_arg_entry >= 0)
        play_index(0);
    update_window_title();

    while (GetMessageA(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    pl_save_m3u(g_m3u_path);
    settings_save();
    eng_close();
    pl_clear();
    if (g_mem)
    {
        SelectObject(g_mem, g_bmp_old);
        DeleteObject(g_bmp);
        DeleteDC(g_mem);
    }
    DeleteObject(g_font);
    DeleteObject(g_font_small);
    CoUninitialize();
    DeleteCriticalSection(&g_lyr_cs);
    return 0;
}
