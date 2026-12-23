/*
  reaper_flame: an "MP3 (FLAME)" render format for REAPER.

  Encodes with FLAME (https://github.com/marcoarment/flame), loaded at run time from
  UserPlugins/FLAME/libflame.dylib. Constant bitrate only, which is where FLAME's tuning applies.
  Quality is FLAME's own default (2) unless set to 5; stereo mode is FLAME's default, and only mono
  output sets it. With Embed metadata on, REAPER's Render Metadata is written as an ID3 tag the way
  REAPER's own MP3 format writes it.

  Structure follows Cockos's pcmsink_mp3lame.cpp and example_raw from the REAPER SDK
  (LGPL 2.1 and zlib licences). Copyright (C) 2026 Yeaton Studios LLC. LGPL 2.1 or later.
*/

#include "../build/WDL/WDL/swell/swell.h"
#include "../build/WDL/WDL/swell/swell-dlggen.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../build/reaper-sdk/sdk/reaper_plugin.h"

#include "../build/WDL/WDL/wdlstring.h"
#include "../build/WDL/WDL/heapbuf.h"
#include "../build/WDL/WDL/wdlcstring.h"

#include "../build/WDL/WDL/assocarray.h"
static void (*update_disk_counters)(int read, int write); // WDL filewrite.h hook, unused
#include "../build/WDL/WDL/metadata.h"

#define FLAME_FOURCC REAPER_FOURCC('f', 'l', 'm', '3')
#define CFG_VERSION 3
#define CFG_SIZE 16
#define DEFAULT_BITRATE 80
#define DEFAULTS_SECTION "flame mp3 encoder defaults"

// From FLAME's lame.h: what lame_encode_flush() can write with the default lookahead.
#define FLAME_LOOKAHEAD_FRAMES 48
#define FLAME_FLUSH_BUFFER_SIZE (7200 + FLAME_LOOKAHEAD_FRAMES * 1441)

#define IDD_FLAME_CFG 1001
#define IDC_BITRATE 1002
#define IDC_BITRATE_LBL 1003
#define IDC_INFO 1004
#define IDC_QUALITY_LBL 1011
#define IDC_QUALITY 1012

HINSTANCE g_hInst;

// ---------------------------------------------------------------------------------------------
// Host functions (looked up by name; any may be missing)

static void (*ShowConsoleMsg)(const char *msg);
static const char *(*get_ini_file)();
static const char *(*EnumCurrentSinkMetadata)(int cnt, const char **id);
static void (*resolve_fn)(const char *in, char *out, int outlen);
static REAPER_PeakBuild_Interface *(*PeakBuild_CreateEx)(PCM_source *src, const char *fn, int srate, int nch, int flags);
static void (*SetCurrentSinkError)(const char *errmsg, const char *fn);
static REAPER_Resample_Interface *(*Resampler_Create)();

static void Report(const char *msg)
{
  if (ShowConsoleMsg) ShowConsoleMsg(msg);
  fprintf(stderr, "%s", msg);
}

// ---------------------------------------------------------------------------------------------
// FLAME library

typedef void *lame_t;
enum { LAME_MONO = 3, LAME_VBR_OFF = 0 };

static struct
{
  lame_t (*init)();
  int (*close)(lame_t);
  int (*set_in_samplerate)(lame_t, int);
  int (*set_out_samplerate)(lame_t, int);
  int (*set_num_channels)(lame_t, int);
  int (*set_mode)(lame_t, int);
  int (*set_brate)(lame_t, int);
  int (*set_quality)(lame_t, int);
  int (*set_VBR)(lame_t, int);
  int (*set_bWriteVbrTag)(lame_t, int);
  void (*set_write_id3tag_automatic)(lame_t, int);
  int (*init_params)(lame_t);
  int (*encode_ieee_float)(lame_t, const float *, const float *, int, unsigned char *, int);
  int (*encode_flush)(lame_t, unsigned char *, int);
  size_t (*get_lametag_frame)(lame_t, unsigned char *, size_t);
  const char *(*get_version)();
  const char *(*get_short_version)();
} flame;

static char s_flame_path[2048];
static char s_flame_error[512];
static bool s_flame_ok;

static bool LoadFlame()
{
  Dl_info info = {};
  if (!dladdr((void *)&LoadFlame, &info) || !info.dli_fname)
  {
    snprintf(s_flame_error, sizeof(s_flame_error), "can't find this plug-in's folder");
    return false;
  }
  lstrcpyn_safe(s_flame_path, info.dli_fname, sizeof(s_flame_path));
  char *slash = strrchr(s_flame_path, '/');
  if (slash) *slash = 0;
  lstrcatn(s_flame_path, "/FLAME/libflame.dylib", sizeof(s_flame_path));

  void *lib = dlopen(s_flame_path, RTLD_NOW | RTLD_LOCAL);
  if (!lib)
  {
    const char *e = dlerror();
    snprintf(s_flame_error, sizeof(s_flame_error), "%s", e ? e : "dlopen failed");
    return false;
  }

#define GET(field, name) *(void **)&flame.field = dlsym(lib, name); if (!flame.field) missing = name;
  const char *missing = NULL;
  GET(init, "lame_init")
  GET(close, "lame_close")
  GET(set_in_samplerate, "lame_set_in_samplerate")
  GET(set_out_samplerate, "lame_set_out_samplerate")
  GET(set_num_channels, "lame_set_num_channels")
  GET(set_mode, "lame_set_mode")
  GET(set_brate, "lame_set_brate")
  GET(set_quality, "lame_set_quality")
  GET(set_VBR, "lame_set_VBR")
  GET(set_bWriteVbrTag, "lame_set_bWriteVbrTag")
  GET(set_write_id3tag_automatic, "lame_set_write_id3tag_automatic")
  GET(init_params, "lame_init_params")
  GET(encode_ieee_float, "lame_encode_buffer_ieee_float")
  GET(encode_flush, "lame_encode_flush")
  GET(get_lametag_frame, "lame_get_lametag_frame")
  GET(get_version, "get_lame_version")
  GET(get_short_version, "get_lame_short_version")
#undef GET
  if (missing)
  {
    snprintf(s_flame_error, sizeof(s_flame_error), "%s has no %s", s_flame_path, missing);
    dlclose(lib);
    memset(&flame, 0, sizeof(flame));
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------
// Configuration, little-endian ints: { fourcc, version, bitrate, quality }, 16 bytes (v3). v1 had 0 for
// quality; v2 (podcast tags, removed) added a show file's path after these, which is ignored.

static const int s_bitrates[] = { 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 };
static const int s_numbitrates = sizeof(s_bitrates) / sizeof(s_bitrates[0]);

static bool IsValidBitrate(int br)
{
  for (int i = 0; i < s_numbitrates; ++i) if (s_bitrates[i] == br) return true;
  return false;
}

static int ConfigBitrate(const void *cfg, int cfg_l)
{
  if (cfg && cfg_l >= 16 && ((const int *)cfg)[0] == FLAME_FOURCC)
  {
    int br = REAPER_MAKELEINT(((const int *)cfg)[2]);
    if (IsValidBitrate(br)) return br;
  }
  return 0;
}

// Quality: 0 (and every v1 config) leaves it to FLAME, which uses 2, the setting its published comparisons
// use; otherwise LAME's quality + 1 (6 is quality 5, faster).
static int ConfigQuality(const void *cfg, int cfg_l)
{
  if (!cfg || cfg_l < 16 || ((const int *)cfg)[0] != FLAME_FOURCC) return -1;
  int q = REAPER_MAKELEINT(((const int *)cfg)[3]) - 1;
  return (q >= 0 && q <= 9) ? q : -1;
}

static const struct { int quality; const char *name; } s_qualities[] = {
  { -1, "2, FLAME default" }, { 5, "5, faster" },
};
static const int s_numqualities = sizeof(s_qualities) / sizeof(s_qualities[0]);

static void MakeConfig(void *buf, int bitrate, int quality)
{
  int *p = (int *)buf;
  p[0] = FLAME_FOURCC;
  p[1] = REAPER_MAKELEINT(CFG_VERSION);
  p[2] = REAPER_MAKELEINT(bitrate);
  p[3] = REAPER_MAKELEINT(quality >= 0 ? quality + 1 : 0);
}

static int DefaultBitrate()
{
  if (!get_ini_file) return DEFAULT_BITRATE;
  int br = GetPrivateProfileInt(DEFAULTS_SECTION, "bitrate", DEFAULT_BITRATE, get_ini_file());
  return IsValidBitrate(br) ? br : DEFAULT_BITRATE;
}

static void SaveDefaultBitrate(int br)
{
  if (!get_ini_file || !IsValidBitrate(br)) return;
  char buf[32];
  snprintf(buf, sizeof(buf), "%d", br);
  WritePrivateProfileString(DEFAULTS_SECTION, "bitrate", buf, get_ini_file());
}

// FLAME's tuning applies to CBR at 44.1 and 48 kHz up to 160 kbps per channel.
static int FixSampleRate(int sr) { return sr > 44100 ? 48000 : 44100; }

// ---------------------------------------------------------------------------------------------
// The sink

class PCM_sink_flame : public PCM_sink
{
public:
  PCM_sink_flame(const char *fn, void *cfg, int cfg_l, int nch, int srate, bool buildpeaks)
  {
    m_fn.Set(fn);
    m_nch = nch > 1 ? 2 : 1;
    m_srate = FixSampleRate(srate);
    m_bitrate = ConfigBitrate(cfg, cfg_l);
    m_quality = ConfigQuality(cfg, cfg_l);
    if (!m_bitrate) m_bitrate = DEFAULT_BITRATE;
    m_lensamples = 0;
    m_filesize = 0;
    m_id3len = 0;
    m_failed = false;
    m_lame = NULL;
    m_peakbuild = NULL;
    m_created = false;
    m_resampler = NULL;
    m_srate_in = srate;
    m_fp = NULL;

    // Like REAPER's own MP3 format: other rates are resampled here, with REAPER's resampler.
    if (srate != m_srate)
    {
      m_resampler = Resampler_Create ? Resampler_Create() : NULL;
      if (!m_resampler)
      {
        if (SetCurrentSinkError) SetCurrentSinkError("MP3 (FLAME) writes 44.1 or 48 kHz; set the render sample rate to one of them", fn);
        return;
      }
      m_resampler->SetRates(m_srate_in, m_srate);
      m_resampler->Extended(RESAMPLE_EXT_SETFEEDMODE, (void *)(INT_PTR)1, 0, 0);
    }

    m_fp = fopen(fn, "w+b");
    m_created = m_fp != NULL;
    if (!m_fp)
    {
      if (SetCurrentSinkError) SetCurrentSinkError("Can't create file", fn);
      return;
    }

    WriteID3();
    if (m_failed) return;

    m_lame = flame.init ? flame.init() : NULL;
    if (!m_lame) { Fail("FLAME didn't start: %s", s_flame_error[0] ? s_flame_error : "lame_init failed"); return; }
    flame.set_in_samplerate(m_lame, m_srate);
    flame.set_out_samplerate(m_lame, m_srate);
    flame.set_num_channels(m_lame, m_nch);
    if (m_nch == 1) flame.set_mode(m_lame, LAME_MONO);
    flame.set_VBR(m_lame, LAME_VBR_OFF);
    flame.set_brate(m_lame, m_bitrate);
    if (m_quality >= 0) flame.set_quality(m_lame, m_quality); // otherwise FLAME's own default (2)
    flame.set_write_id3tag_automatic(m_lame, 0);
    flame.set_bWriteVbrTag(m_lame, 1);
    int r = flame.init_params(m_lame);
    if (r < 0) { Fail("FLAME refused the settings (lame_init_params returned %d).", r); return; }

    if (buildpeaks && PeakBuild_CreateEx)
      m_peakbuild = PeakBuild_CreateEx(NULL, fn, m_srate, m_nch, 1);
  }

  bool IsOpen() { return m_fp != NULL; }

  ~PCM_sink_flame()
  {
    if (m_lame && m_resampler && !m_failed)
    {
      // what the resampler still holds
      int len = (int)(m_resampler->GetCurrentLatency() * m_srate);
      ReaSample *in = NULL;
      len = m_resampler->ResamplePrepare(len, m_nch, &in);
      ReaSample *out = m_resampled.ResizeOK(len * m_nch, false);
      len = out ? m_resampler->ResampleOut(out, 0, len, m_nch) : 0;
      if (len > 0)
      {
        ReaSample *ch[2] = { out, m_nch > 1 ? out + 1 : out };
        Encode(ch, len, m_nch);
      }
    }
    if (m_lame)
    {
      if (!m_failed)
      {
        unsigned char *out = m_out.ResizeOK(FLAME_FLUSH_BUFFER_SIZE * 2, false);
        int a = out ? flame.encode_flush(m_lame, out, m_out.GetSize()) : -1;
        if (a < 0) Fail("FLAME couldn't write the end of the stream (lame_encode_flush returned %d).", a);
        else Write(out, a);
      }
      if (!m_failed && m_fp)
      {
        // The LAME tag frame (encoder delay and padding) replaces the empty frame after the ID3 tag.
        unsigned char tag[8192];
        size_t t = flame.get_lametag_frame(m_lame, tag, sizeof(tag));
        if (t > 0 && t <= sizeof(tag))
        {
          fflush(m_fp);
          long end = ftell(m_fp);
          fseek(m_fp, m_id3len, SEEK_SET);
          if (fwrite(tag, 1, t, m_fp) != t) Fail("Couldn't write the LAME tag frame.");
          fseek(m_fp, end, SEEK_SET);
        }
        else
        {
          Fail("FLAME returned no LAME tag frame (%d bytes), so players can't trim to the exact length.", (int)t);
        }
      }
      flame.close(m_lame);
      m_lame = NULL;
    }
    if (m_fp)
    {
      if (fclose(m_fp) != 0) Fail("Couldn't finish writing the file.");
      m_fp = NULL;
    }
    if (!m_failed && m_nonfinite > 0)
    {
      WDL_FastString msg;
      msg.SetFormatted(4096, "MP3 (FLAME): %s: %lld samples were not numbers (NaN or infinite) and were written as silence.\n",
                       m_fn.Get(), (long long)m_nonfinite);
      Report(msg.Get());
    }
    if (m_failed && m_created)
    {
      unlink(m_fn.Get());
      WDL_FastString msg;
      msg.SetFormatted(4096, "MP3 (FLAME): %s was not kept: %s\n", m_fn.Get(), m_error.Get());
      Report(msg.Get());
    }
    delete m_peakbuild;
    delete m_resampler;
  }

  void GetOutputInfoString(char *buf, int buflen)
  {
    snprintf(buf, buflen, "MP3 (FLAME) %d Hz %s, %d kbps CBR", m_srate, m_nch == 1 ? "mono" : "stereo", m_bitrate);
  }
  const char *GetFileName() { return m_fn.Get(); }
  int GetNumChannels() { return m_nch; }
  double GetLength() { return m_lensamples / (double)m_srate; }
  INT64 GetFileSize() { return m_filesize; }

  int GetLastSecondPeaks(int sz, ReaSample *buf) { return m_peakbuild ? m_peakbuild->GetLastSecondPeaks(sz, buf) : 0; }
  void GetPeakInfo(PCM_source_peaktransfer_t *block)
  {
    if (m_peakbuild) m_peakbuild->GetPeakInfo(block);
    else block->peaks_out = 0;
  }

  void WriteMIDI(MIDI_eventlist *events, int len, double samplerate) { }

  void WriteDoubles(ReaSample **samples, int len, int nch, int offset, int spacing)
  {
    if (len < 1 || !m_lame || m_failed) return;

    ReaSample *ch[2];
    ch[0] = samples[0] + offset;
    ch[1] = nch > 1 ? samples[1] + offset : samples[0] + offset;

    if (m_resampler)
    {
      ReaSample *in = NULL;
      int n = m_resampler->ResamplePrepare(len, m_nch, &in);
      for (int c = 0; c < m_nch; ++c)
        for (int i = 0; i < n; ++i) in[i * m_nch + c] = ch[c][i * spacing];
      int max_out = (int)ceil(n * (double)m_srate / (double)m_srate_in);
      ReaSample *out = m_resampled.ResizeOK(max_out * m_nch, false);
      if (!out) { Fail("Out of memory."); return; }
      len = m_resampler->ResampleOut(out, n, max_out, m_nch);
      ch[0] = out;
      ch[1] = m_nch > 1 ? out + 1 : out;
      spacing = m_nch;
    }
    Encode(ch, len, spacing);
  }

  void Encode(ReaSample **ch, int len, int spacing)
  {
    if (len < 1) return;
    if (m_peakbuild) m_peakbuild->ProcessSamples(ch, len, m_nch, 0, spacing);

    const int chunk = 8192;
    for (int done = 0; done < len && !m_failed; done += chunk)
    {
      int n = len - done < chunk ? len - done : chunk;
      // One plane per channel; FLAME reads only the first when encoding mono.
      float *pcm = m_pcm.ResizeOK(n * m_nch, false);
      int outsz = n + n / 4 + 7200 + FLAME_FLUSH_BUFFER_SIZE;
      unsigned char *out = m_out.ResizeOK(outsz, false);
      if (!pcm || !out) { Fail("Out of memory."); return; }

      for (int c = 0; c < m_nch; ++c)
      {
        float *plane = pcm + c * n;
        for (int i = 0; i < n; ++i)
        {
          double v = ch[c][(done + i) * spacing];
          if (!isfinite(v)) { v = 0.0; ++m_nonfinite; }
          plane[i] = (float)v;
        }
      }
      int a = flame.encode_ieee_float(m_lame, pcm, m_nch > 1 ? pcm + n : pcm, n, out, outsz);
      if (a < 0) { Fail("FLAME stopped encoding (error %d).", a); return; }
      Write(out, a);
      m_lensamples += n;
    }
  }

  int Extended(int call, void *parm1, void *parm2, void *parm3)
  {
    if (call == PCM_SINK_EXT_VERIFYFMT && parm1 && parm2)
    {
      // channels only, as REAPER's own MP3 format; the sample rate is resampled here
      *(int *)parm2 = *(int *)parm2 > 1 ? 2 : 1;
      return 1;
    }
    return 0;
  }

private:
  void Fail(const char *fmt, ...)
  {
    if (m_failed) return;
    m_failed = true;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    m_error.Set(buf);
    if (SetCurrentSinkError) SetCurrentSinkError(buf, m_fn.Get());
  }

  void Write(const void *p, int n)
  {
    if (n <= 0 || !m_fp) return;
    if (fwrite(p, 1, n, m_fp) != (size_t)n) { Fail("Couldn't write to the file (disk full?)."); return; }
    m_filesize += n;
  }

  // REAPER's Render Metadata (ID3:...), written the way REAPER's own MP3 format writes it. Nothing is
  // written with Embed metadata off.
  void WriteID3()
  {
    if (!EnumCurrentSinkMetadata) return;
    WDL_StringKeyedArray<char *> metadata(false, WDL_StringKeyedArray<char *>::freecharptr);
    int cnt = 0;
    const char *key = NULL, *val = NULL;
    while ((val = EnumCurrentSinkMetadata(cnt++, &key)))
      if (key && val && val[0]) metadata.AddUnsorted(key, strdup(val));
    metadata.Resort();

    const char *picfn = metadata.Get("ID3:APIC_FILE");
    if (picfn && picfn[0] && resolve_fn)
    {
      char resolved[2048];
      resolved[0] = 0;
      resolve_fn(picfn, resolved, sizeof(resolved));
      if (resolved[0] && strcmp(picfn, resolved)) metadata.Insert("ID3:APIC_FILE", strdup(resolved));
    }

    WDL_HeapBuf hb;
    if (metadata.GetSize() && PackID3Chunk(&hb, &metadata, false, NULL, 0, NULL) && hb.GetSize() > 0)
    {
      Write(hb.Get(), hb.GetSize());
      m_id3len = hb.GetSize();
    }
  }

  FILE *m_fp;
  WDL_String m_fn, m_error;
  int m_nch, m_srate, m_srate_in, m_bitrate, m_quality, m_id3len;
  REAPER_Resample_Interface *m_resampler;
  WDL_TypedBuf<ReaSample> m_resampled;
  INT64 m_lensamples, m_filesize, m_nonfinite = 0;
  bool m_failed, m_created;
  lame_t m_lame;
  REAPER_PeakBuild_Interface *m_peakbuild;
  WDL_TypedBuf<float> m_pcm;
  WDL_TypedBuf<unsigned char> m_out;
};

// ---------------------------------------------------------------------------------------------
// Registration and the settings panel in the Render dialog

static unsigned int GetFmt(const char **desc)
{
  if (desc) *desc = "MP3 (FLAME)";
  return FLAME_FOURCC;
}

static const char *GetExtension(const void *cfg, int cfg_l)
{
  return (cfg_l >= 4 && *((const int *)cfg) == FLAME_FOURCC) ? "mp3" : NULL;
}

static WDL_DLGRET ConfigProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
  switch (msg)
  {
    case WM_INITDIALOG:
    {
      const void *cfg = ((const void **)lParam)[0];
      int cfg_l = (int)(INT_PTR)((const void **)lParam)[1];
      int br = ConfigBitrate(cfg, cfg_l);
      if (!br) br = DefaultBitrate();
      char info[1024];
      if (s_flame_ok)
        snprintf(info, sizeof(info), "Constant bitrate, FLAME %s",
                 flame.get_short_version ? flame.get_short_version() : "?");
      else
        snprintf(info, sizeof(info), "FLAME isn't loaded: %s", s_flame_error);
      SetDlgItemText(hwnd, IDC_INFO, info);

      int sel = 0;
      for (int i = 0; i < s_numbitrates; ++i)
      {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d kbps", s_bitrates[i]);
        SendDlgItemMessage(hwnd, IDC_BITRATE, CB_ADDSTRING, 0, (LPARAM)buf);
        if (s_bitrates[i] == br) sel = i;
      }
      SendDlgItemMessage(hwnd, IDC_BITRATE, CB_SETCURSEL, sel, 0);

      int q = ConfigQuality(cfg, cfg_l), qsel = 0;
      for (int i = 0; i < s_numqualities; ++i)
      {
        SendDlgItemMessage(hwnd, IDC_QUALITY, CB_ADDSTRING, 0, (LPARAM)s_qualities[i].name);
        if (s_qualities[i].quality == q) qsel = i;
      }
      SendDlgItemMessage(hwnd, IDC_QUALITY, CB_SETCURSEL, qsel, 0);
      return 0;
    }
    case WM_USER + 1024: // REAPER asks for the size (wParam), then for the configuration (lParam)
    {
      if (wParam) *(int *)wParam = CFG_SIZE;
      if (lParam)
      {
        int i = (int)SendDlgItemMessage(hwnd, IDC_BITRATE, CB_GETCURSEL, 0, 0);
        int br = (i >= 0 && i < s_numbitrates) ? s_bitrates[i] : DEFAULT_BITRATE;
        int qi = (int)SendDlgItemMessage(hwnd, IDC_QUALITY, CB_GETCURSEL, 0, 0);
        int q = (qi >= 0 && qi < s_numqualities) ? s_qualities[qi].quality : -1;
        MakeConfig((void *)lParam, br, q);
      }
      return 0;
    }
    case WM_DESTROY:
    {
      int i = (int)SendDlgItemMessage(hwnd, IDC_BITRATE, CB_GETCURSEL, 0, 0);
      if (i >= 0 && i < s_numbitrates) SaveDefaultBitrate(s_bitrates[i]);
      return 0;
    }
  }
  return 0;
}

static HWND ShowConfig(const void *cfg, int cfg_l, HWND parent)
{
  if (cfg_l >= 4 && *((const int *)cfg) == FLAME_FOURCC)
  {
    const void *x[2] = { cfg, (void *)(INT_PTR)cfg_l };
    return CreateDialogParam(g_hInst, MAKEINTRESOURCE(IDD_FLAME_CFG), parent, ConfigProc, (LPARAM)x);
  }
  return 0;
}

static PCM_sink *CreateSink(const char *filename, void *cfg, int cfg_l, int nch, int srate, bool buildpeaks)
{
  if (cfg_l >= 4 && *((int *)cfg) == FLAME_FOURCC)
  {
    PCM_sink_flame *v = new PCM_sink_flame(filename, cfg, cfg_l, nch, srate, buildpeaks);
    if (v->IsOpen()) return v;
    delete v;
  }
  return 0;
}

static int ExtendedSinkInfo(int call, void *parm1, void *parm2, void *parm3)
{
  int len = (int)(INT_PTR)parm2;
  if (len < 4 || !parm1 || *((int *)parm1) != FLAME_FOURCC) return 0;
  int br = ConfigBitrate(parm1, len);
  if (!br) br = DEFAULT_BITRATE;
  if (call == PCMSINKEXT_GETFORMATDESC && parm3)
  {
    int q = ConfigQuality(parm1, len);
    if (q >= 0) sprintf((char *)parm3, "%d kbps MP3 (FLAME, quality %d)", br, q);
    else sprintf((char *)parm3, "%d kbps MP3 (FLAME)", br);
    return 1;
  }
  if (call == PCMSINKEXT_GETFORMATDATARATE) return br * 1000 / 8;
  return 0;
}

static pcmsink_register_ext_t s_sinkreg = { { GetFmt, GetExtension, ShowConfig, CreateSink }, ExtendedSinkInfo };

SWELL_DEFINE_DIALOG_RESOURCE_BEGIN(IDD_FLAME_CFG, SWELL_DLG_WS_CHILD | SWELL_DLG_WS_FLIPPED | SWELL_DLG_WS_NOAUTOSIZE, "", 288, 26, 1.8)
BEGIN
  LTEXT "Bitrate:", IDC_BITRATE_LBL, 0, 3, 34, 10
  COMBOBOX IDC_BITRATE, 90, 0, 70, 200, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP
  LTEXT "Quality:", IDC_QUALITY_LBL, 166, 3, 32, 10
  COMBOBOX IDC_QUALITY, 200, 0, 78, 200, CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP
  LTEXT "", IDC_INFO, 0, 16, 285, 9
END
SWELL_DEFINE_DIALOG_RESOURCE_END(IDD_FLAME_CFG)

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t *rec)
{
  g_hInst = hInstance;
  if (!rec) return 0; // unload
  if (rec->caller_version != REAPER_PLUGIN_VERSION || !rec->GetFunc || !rec->Register) return 0;

  *(void **)&ShowConsoleMsg = rec->GetFunc("ShowConsoleMsg");
  *(void **)&get_ini_file = rec->GetFunc("get_ini_file");
  *(void **)&EnumCurrentSinkMetadata = rec->GetFunc("EnumCurrentSinkMetadata");
  *(void **)&resolve_fn = rec->GetFunc("resolve_fn");
  *(void **)&PeakBuild_CreateEx = rec->GetFunc("PeakBuild_CreateEx");
  *(void **)&SetCurrentSinkError = rec->GetFunc("SetCurrentSinkError");
  *(void **)&Resampler_Create = rec->GetFunc("Resampler_Create");

  s_flame_ok = LoadFlame();
  // Registered even without FLAME, so the settings panel can say what's wrong.
  if (!rec->Register("pcmsink_ext", &s_sinkreg)) rec->Register("pcmsink", &s_sinkreg);
  rec->Register("ext_name", (void *)"MP3 (FLAME) render format");
  rec->Register("ext_vendor", (void *)"Yeaton Studios");
  return 1;
}
