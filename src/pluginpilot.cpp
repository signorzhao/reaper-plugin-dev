// STL first — then REAPER/SWELL headers (SWELL macros would otherwise break <algorithm>).
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cctype>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif

#include "pluginpilot.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>
#else
// pluginpilot.h -> reaper_plugin.h already pulled swell.h
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#ifdef move
#undef move
#endif
#ifdef small
#undef small
#endif
#endif

// Cross-platform shims (SWELL is not full Win32)
#ifndef _WIN32
#ifndef GET_WHEEL_DELTA_WPARAM
#define GET_WHEEL_DELTA_WPARAM(wp) ((short)HIWORD(wp))
#endif
#ifndef WS_EX_CLIENTEDGE
#define WS_EX_CLIENTEDGE 0x00000200L
#endif
#ifndef ES_AUTOHSCROLL
#define ES_AUTOHSCROLL 0x0080L
#endif
#ifndef WS_CLIPCHILDREN
#define WS_CLIPCHILDREN 0
#endif
#ifndef WS_CLIPSIBLINGS
#define WS_CLIPSIBLINGS 0
#endif
#ifndef SWP_NOZORDER
#define SWP_NOZORDER 0x0004
#endif
#ifndef SWP_NOACTIVATE
#define SWP_NOACTIVATE 0x0010
#endif
static inline void MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL repaint)
{
  SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
  (void)repaint;
}
static inline void AppendMenuCompat(HMENU menu, UINT flags, UINT_PTR id, const char* str)
{
  InsertMenu(menu, -1, MF_BYPOSITION | flags, id, str);
}
#define AppendMenu AppendMenuCompat
#endif

// ---------------------------------------------------------------------------
// REAPER API pointers used by PluginPilot
// ---------------------------------------------------------------------------

static int (*PP_plugin_register)(const char* name, void* infostruct);
static void (*PP_Undo_BeginBlock)();
static void (*PP_Undo_EndBlock)(const char* desc, int extra_flags);
static bool (*PP_EnumInstalledFX)(int index, const char** nameOut, const char** identOut);
static int (*PP_TrackFX_AddByName)(MediaTrack* track, const char* fxname, bool recFX, int instantiate);
static int (*PP_TakeFX_AddByName)(MediaItem_Take* take, const char* fxname, int instantiate);
static MediaTrack* (*PP_GetSelectedTrack)(ReaProject* proj, int seltrackidx);
static int (*PP_CountSelectedMediaItems)(ReaProject* proj);
static MediaItem* (*PP_GetSelectedMediaItem)(ReaProject* proj, int selitem);
static MediaItem_Take* (*PP_GetActiveTake)(MediaItem* item);
static MediaItem* (*PP_GetItemFromPoint)(int screen_x, int screen_y, bool allow_locked, MediaItem_Take** takeOutOptional);
static MediaTrack* (*PP_GetThingFromPoint)(int screen_x, int screen_y, char* infoOut, int infoOut_sz);
static void (*PP_DockWindowAddEx)(HWND hwnd, const char* name, const char* identstr, bool allowShow);
static void (*PP_DockWindowRemove)(HWND hwnd);
static void (*PP_DockWindowActivate)(HWND hwnd);
static bool (*PP_AddExtensionsMainMenu)();
static HWND (*PP_GetMainHwnd)();
static const char* (*PP_GetExtState)(const char* section, const char* key);
static void (*PP_SetExtState)(const char* section, const char* key, const char* value, bool persist);
static bool (*PP_HasExtState)(const char* section, const char* key);
static const char* (*PP_GetResourcePath)();

static REAPER_PLUGIN_HINSTANCE g_hInstance = 0;
static HWND g_mainHwnd = 0;
static int g_cmdShowPanel = 0;
static HWND g_hwndPanel = 0;
static HWND g_hwndSearch = 0;
static bool g_panelVisible = false;
static std::string g_statusMsg;
static HFONT g_fontNormal = 0;
static HFONT g_fontBold = 0;
static HFONT g_fontSmall = 0;
static HBRUSH g_brBg = 0;
static HBRUSH g_brRowAlt = 0;
static HBRUSH g_brHeader = 0;
static HBRUSH g_brChipOn = 0;
static HBRUSH g_brExpanded = 0;

static const char* kWndClass = "enz_PluginPilotPanel";
static const char* kDockIdent = "enz_pluginpilot";
static const char* kExtSection = "enz_PluginPilot";
static const int kIdSearch = 1001;

// Layout (narrow dark panel)
static const int kTitleH = 24;
static const int kSearchH = 24;
static const int kChipH = 26;
static const int kFooterH = 22;
static const int kRowH = 28;
static const int kSimilarRowH = 22;
static const int kSimilarHeaderH = 18;
static const int kBarW = 36;
static const int kBtnW = 36;
static const int kBtnH = 18;
static const int kPad = 6;

enum FilterChip {
  kChipFrequent = 0,
  kChipAll,
  kChipEffects,
  kChipInstruments,
  kChipFolders,
  kChipCount
};

static const char* kChipLabels[kChipCount] = {
  "\xe5\xb8\xb8\xe7\x94\xa8",           // 常用
  "\xe5\x85\xa8\xe9\x83\xa8",           // 全部
  "\xe6\x95\x88\xe6\x9e\x9c",           // 效果
  "\xe4\xb9\x90\xe5\x99\xa8",           // 乐器
  "\xe6\x96\x87\xe4\xbb\xb6\xe5\xa4\xb9" // 文件夹
};

// ---------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------

struct PluginEntry {
  std::string displayName; // full REAPER name for AddByName
  std::string name;
  std::string vendor;
  std::string type;        // VST / VST3 / JS / CLAP / AU / ...
  std::string ident;
  std::string folder;      // from ident path if any, else vendor
  std::string category;    // type + vendor for search
  bool isInstrument;
  int usageSim;
  int usageReal;
};

static std::vector<PluginEntry> g_plugins;
static std::vector<int> g_filtered; // indices into g_plugins
static int g_expanded = -1;         // index into g_filtered
static std::vector<int> g_similar;  // indices into g_plugins
static int g_activeChip = kChipFrequent;
static int g_scrollY = 0;
static int g_maxUsage = 1;
static bool g_similarityApprox = true; // EnumInstalledFX has no subcategory

// Drag state
static bool g_dragging = false;
static bool g_dragArmed = false;
static int g_dragPlugin = -1; // index into g_plugins
static POINT g_dragStart;

static std::string ToLower(const std::string& s)
{
  std::string o = s;
  for (size_t i = 0; i < o.size(); ++i)
    o[i] = (char)tolower((unsigned char)o[i]);
  return o;
}

static uint32_t HashFNV(const std::string& s)
{
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < s.size(); ++i) {
    h ^= (uint32_t)(unsigned char)s[i];
    h *= 16777619u;
  }
  return h;
}

static std::string SanitizeKey(const std::string& name)
{
  char buf[64];
  snprintf(buf, sizeof(buf), "u_%08x", (unsigned)HashFNV(name));
  return std::string(buf);
}

static int LoadRealUsage(const std::string& displayName)
{
  if (!PP_GetExtState) return 0;
  std::string key = SanitizeKey(displayName);
  const char* v = PP_GetExtState(kExtSection, key.c_str());
  if (!v || !*v) return 0;
  return atoi(v);
}

static void SaveRealUsage(const std::string& displayName, int count)
{
  if (!PP_SetExtState) return;
  std::string key = SanitizeKey(displayName);
  char buf[32];
  snprintf(buf, sizeof(buf), "%d", count);
  PP_SetExtState(kExtSection, key.c_str(), buf, true);
}

static int EffectiveUsage(const PluginEntry& p)
{
  return p.usageReal > 0 ? p.usageReal : p.usageSim;
}

// Parse "VST3: Name (Vendor)" / "VSTi: Name (Vendor)" / "JS: path/name" etc.
static void ParseFxName(const char* full, PluginEntry& out)
{
  out.displayName = full ? full : "";
  out.name = out.displayName;
  out.vendor.clear();
  out.type.clear();
  out.isInstrument = false;

  std::string s = out.displayName;
  size_t colon = s.find(':');
  if (colon != std::string::npos && colon < 12) {
    out.type = s.substr(0, colon);
    // trim spaces after colon
    size_t start = colon + 1;
    while (start < s.size() && s[start] == ' ') ++start;
    s = s.substr(start);

    std::string tlow = ToLower(out.type);
    if (!tlow.empty() && tlow[tlow.size() - 1] == 'i')
      out.isInstrument = true;
    if (tlow.find("vsti") != std::string::npos ||
        tlow.find("aui") != std::string::npos ||
        tlow.find("clapi") != std::string::npos)
      out.isInstrument = true;
  }

  // Vendor in trailing "(Vendor)"
  if (!s.empty() && s[s.size() - 1] == ')') {
    size_t open = s.rfind('(');
    if (open != std::string::npos && open > 0) {
      out.vendor = s.substr(open + 1, s.size() - open - 2);
      // trim trailing space before (
      size_t end = open;
      while (end > 0 && s[end - 1] == ' ') --end;
      s = s.substr(0, end);
    }
  }

  out.name = s;
  out.category = out.type + " " + out.vendor;
}

static std::string FolderFromIdent(const char* ident, const std::string& vendor)
{
  if (!ident || !*ident) return vendor.empty() ? std::string("(unknown)") : vendor;
  std::string id = ident;
  // JS:folder/name or path-like
  size_t colon = id.find(':');
  std::string path = (colon != std::string::npos) ? id.substr(colon + 1) : id;
  // normalize slashes
  for (size_t i = 0; i < path.size(); ++i)
    if (path[i] == '\\') path[i] = '/';
  size_t slash = path.find_last_of('/');
  if (slash != std::string::npos && slash > 0)
    return path.substr(0, slash);
  return vendor.empty() ? std::string("(unknown)") : vendor;
}

static void RefreshPluginList()
{
  g_plugins.clear();
  if (!PP_EnumInstalledFX) return;

  const char* name = 0;
  const char* ident = 0;
  for (int i = 0; PP_EnumInstalledFX(i, &name, &ident); ++i) {
    if (!name || !*name) continue;
    PluginEntry e;
    ParseFxName(name, e);
    e.ident = ident ? ident : "";
    e.folder = FolderFromIdent(ident, e.vendor);
    e.usageSim = (int)(HashFNV(e.name) % 200);
    e.usageReal = LoadRealUsage(e.displayName);
    g_plugins.push_back(e);
  }

  g_maxUsage = 1;
  for (size_t i = 0; i < g_plugins.size(); ++i)
    g_maxUsage = std::max(g_maxUsage, EffectiveUsage(g_plugins[i]));
}

static bool MatchesQuery(const PluginEntry& p, const std::string& qLower)
{
  if (qLower.empty()) return true;
  if (ToLower(p.name).find(qLower) != std::string::npos) return true;
  if (ToLower(p.vendor).find(qLower) != std::string::npos) return true;
  if (ToLower(p.type).find(qLower) != std::string::npos) return true;
  if (ToLower(p.category).find(qLower) != std::string::npos) return true;
  if (ToLower(p.folder).find(qLower) != std::string::npos) return true;
  if (ToLower(p.displayName).find(qLower) != std::string::npos) return true;
  return false;
}

static void SplitWords(const std::string& s, std::vector<std::string>& out)
{
  out.clear();
  std::string cur;
  for (size_t i = 0; i < s.size(); ++i) {
    unsigned char c = (unsigned char)s[i];
    if (isalnum(c)) {
      cur.push_back((char)tolower(c));
    } else if (!cur.empty()) {
      if (cur.size() >= 2) out.push_back(cur);
      cur.clear();
    }
  }
  if (cur.size() >= 2) out.push_back(cur);
}

static float SimilarityScore(const PluginEntry& a, const PluginEntry& b)
{
  // Approximate similarity: shared vendor + shared name words
  // (EnumInstalledFX has no subcategory/tags; old JUCE prototype used | tags)
  float score = 0.0f;
  if (!a.vendor.empty() && ToLower(a.vendor) == ToLower(b.vendor))
    score += 1.5f;

  std::vector<std::string> wa, wb;
  SplitWords(a.name, wa);
  SplitWords(b.name, wb);
  int shared = 0;
  for (size_t i = 0; i < wa.size(); ++i)
    for (size_t j = 0; j < wb.size(); ++j)
      if (wa[i] == wb[j]) { ++shared; break; }
  int total = (int)std::max(wa.size(), wb.size());
  if (total > 0)
    score += (3.0f * (float)shared / (float)total);

  // Same plugin type family
  if (!a.type.empty() && ToLower(a.type) == ToLower(b.type))
    score += 0.25f;

  return score;
}

struct SimilarScored { int idx; float score; };

static void FindSimilar(int pluginIndex, int maxResults)
{
  g_similar.clear();
  if (pluginIndex < 0 || pluginIndex >= (int)g_plugins.size()) return;
  const PluginEntry& target = g_plugins[pluginIndex];

  std::vector<SimilarScored> scored;
  scored.reserve(g_plugins.size());
  for (size_t i = 0; i < g_plugins.size(); ++i) {
    if ((int)i == pluginIndex) continue;
    if (g_plugins[i].displayName == target.displayName) continue;
    float s = SimilarityScore(target, g_plugins[i]);
    if (s > 0.0f) {
      SimilarScored sc;
      sc.idx = (int)i;
      sc.score = s;
      scored.push_back(sc);
    }
  }
  std::sort(scored.begin(), scored.end(),
            [](const SimilarScored& a, const SimilarScored& b) { return a.score > b.score; });
  for (size_t i = 0; i < scored.size() && (int)i < maxResults; ++i)
    g_similar.push_back(scored[i].idx);
}

static void RebuildFiltered()
{
  g_filtered.clear();
  g_expanded = -1;
  g_similar.clear();

  char qbuf[512];
  qbuf[0] = 0;
  if (g_hwndSearch) {
#ifdef _WIN32
    wchar_t wbuf[512];
    GetWindowTextW(g_hwndSearch, wbuf, 512);
    WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, qbuf, sizeof(qbuf), 0, 0);
#else
    GetWindowText(g_hwndSearch, qbuf, sizeof(qbuf));
#endif
  }
  std::string qLower = ToLower(qbuf);

  for (size_t i = 0; i < g_plugins.size(); ++i) {
    const PluginEntry& p = g_plugins[i];
    if (!MatchesQuery(p, qLower)) continue;
    if (g_activeChip == kChipEffects && p.isInstrument) continue;
    if (g_activeChip == kChipInstruments && !p.isInstrument) continue;
    g_filtered.push_back((int)i);
  }

  // Sort
  if (g_activeChip == kChipFolders) {
    std::stable_sort(g_filtered.begin(), g_filtered.end(),
      [](int a, int b) {
        if (g_plugins[a].folder != g_plugins[b].folder)
          return g_plugins[a].folder < g_plugins[b].folder;
        return EffectiveUsage(g_plugins[a]) > EffectiveUsage(g_plugins[b]);
      });
  } else {
    // 常用 / 全部 / 效果 / 乐器: usage descending
    std::stable_sort(g_filtered.begin(), g_filtered.end(),
      [](int a, int b) {
        return EffectiveUsage(g_plugins[a]) > EffectiveUsage(g_plugins[b]);
      });
  }

  g_scrollY = 0;
}

// ---------------------------------------------------------------------------
// Insert helpers
// ---------------------------------------------------------------------------

static void BumpUsage(int pluginIndex)
{
  if (pluginIndex < 0 || pluginIndex >= (int)g_plugins.size()) return;
  PluginEntry& p = g_plugins[pluginIndex];
  int base = EffectiveUsage(p);
  p.usageReal = base + 1;
  SaveRealUsage(p.displayName, p.usageReal);
  g_maxUsage = std::max(g_maxUsage, p.usageReal);
}

static bool InsertOnSelectedTracks(int pluginIndex)
{
  if (pluginIndex < 0 || pluginIndex >= (int)g_plugins.size()) return false;
  if (!PP_GetSelectedTrack || !PP_TrackFX_AddByName) return false;

  const char* fxname = g_plugins[pluginIndex].displayName.c_str();
  int count = 0;
  int sel = 0;
  MediaTrack* tr = 0;
  while ((tr = PP_GetSelectedTrack(0, sel++)) != 0) {
    if (PP_TrackFX_AddByName(tr, fxname, false, -1) >= 0)
      ++count;
  }
  if (count == 0) {
    g_statusMsg = "\xe6\x9c\xaa\xe9\x80\x89\xe4\xb8\xad\xe8\xbd\xa8\xe9\x81\x93"; // 未选中轨道
    return false;
  }
  BumpUsage(pluginIndex);
  char buf[128];
  snprintf(buf, sizeof(buf),
           "\xe5\xb7\xb2\xe6\x8f\x92\xe5\x85\xa5 %d \xe6\x9d\xa1\xe8\xbd\xa8\xe9\x81\x93", // 已插入 N 条轨道
           count);
  g_statusMsg = buf;
  return true;
}

static bool InsertOnSelectedItems(int pluginIndex)
{
  if (pluginIndex < 0 || pluginIndex >= (int)g_plugins.size()) return false;
  if (!PP_CountSelectedMediaItems || !PP_GetSelectedMediaItem ||
      !PP_GetActiveTake || !PP_TakeFX_AddByName)
    return false;

  const char* fxname = g_plugins[pluginIndex].displayName.c_str();
  int n = PP_CountSelectedMediaItems(0);
  if (n <= 0) {
    g_statusMsg = "\xe6\x9c\xaa\xe9\x80\x89\xe4\xb8\xad Item"; // 未选中 Item
    return false;
  }
  int count = 0;
  for (int i = 0; i < n; ++i) {
    MediaItem* item = PP_GetSelectedMediaItem(0, i);
    if (!item) continue;
    MediaItem_Take* take = PP_GetActiveTake(item);
    if (!take) continue;
    if (PP_TakeFX_AddByName(take, fxname, -1) >= 0)
      ++count;
  }
  if (count == 0) {
    g_statusMsg = "\xe6\x97\xa0\xe6\xb3\x95\xe6\x8f\x92\xe5\x85\xa5 Item"; // 无法插入 Item
    return false;
  }
  BumpUsage(pluginIndex);
  char buf[128];
  snprintf(buf, sizeof(buf),
           "\xe5\xb7\xb2\xe6\x8f\x92\xe5\x85\xa5 %d \xe4\xb8\xaa Item",
           count);
  g_statusMsg = buf;
  return true;
}

static void InsertWithUndo(int pluginIndex, bool toItem)
{
  if (PP_Undo_BeginBlock) PP_Undo_BeginBlock();
  bool ok = toItem ? InsertOnSelectedItems(pluginIndex)
                   : InsertOnSelectedTracks(pluginIndex);
  if (PP_Undo_EndBlock) {
    PP_Undo_EndBlock(toItem ? "PluginPilot: insert on item"
                            : "PluginPilot: insert on track", -1);
  }
  (void)ok;
  if (g_hwndPanel) InvalidateRect(g_hwndPanel, 0, FALSE);
}

static void DropAtScreenPoint(int pluginIndex, int sx, int sy)
{
  if (pluginIndex < 0 || pluginIndex >= (int)g_plugins.size()) return;
  const char* fxname = g_plugins[pluginIndex].displayName.c_str();

  // Prefer item hit
  MediaItem_Take* take = 0;
  MediaItem* item = PP_GetItemFromPoint ? PP_GetItemFromPoint(sx, sy, true, &take) : 0;
  if (item) {
    if (!take && PP_GetActiveTake) take = PP_GetActiveTake(item);
    if (take && PP_TakeFX_AddByName) {
      if (PP_Undo_BeginBlock) PP_Undo_BeginBlock();
      if (PP_TakeFX_AddByName(take, fxname, -1) >= 0) {
        BumpUsage(pluginIndex);
        g_statusMsg = "\xe5\xb7\xb2\xe6\x8b\x96\xe5\x85\xa5 Item"; // 已拖入 Item
      }
      if (PP_Undo_EndBlock) PP_Undo_EndBlock("PluginPilot: drag to item", -1);
      if (g_hwndPanel) InvalidateRect(g_hwndPanel, 0, FALSE);
      return;
    }
  }

  char info[256];
  info[0] = 0;
  MediaTrack* tr = PP_GetThingFromPoint
    ? PP_GetThingFromPoint(sx, sy, info, (int)sizeof(info)) : 0;
  if (tr && PP_TrackFX_AddByName) {
    if (PP_Undo_BeginBlock) PP_Undo_BeginBlock();
    if (PP_TrackFX_AddByName(tr, fxname, false, -1) >= 0) {
      BumpUsage(pluginIndex);
      g_statusMsg = "\xe5\xb7\xb2\xe6\x8b\x96\xe5\x85\xa5\xe8\xbd\xa8\xe9\x81\x93"; // 已拖入轨道
    }
    if (PP_Undo_EndBlock) PP_Undo_EndBlock("PluginPilot: drag to track", -1);
    if (g_hwndPanel) InvalidateRect(g_hwndPanel, 0, FALSE);
  }
}

// ---------------------------------------------------------------------------
// Drawing helpers
// ---------------------------------------------------------------------------

static HFONT CreateUiFont(int heightPx, bool bold)
{
#ifdef _WIN32
  LOGFONTW lf;
  memset(&lf, 0, sizeof(lf));
  lf.lfHeight = -heightPx;
  lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
  lf.lfCharSet = DEFAULT_CHARSET;
  lf.lfQuality = CLEARTYPE_QUALITY;
  wcsncpy(lf.lfFaceName, L"Microsoft YaHei", LF_FACESIZE - 1);
  HFONT f = CreateFontIndirectW(&lf);
  if (f) return f;
  wcsncpy(lf.lfFaceName, L"Segoe UI", LF_FACESIZE - 1);
  f = CreateFontIndirectW(&lf);
  if (f) return f;
  return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
#else
  // Prefer CJK-capable fonts on Linux; SWELL CreateFont takes face name.
  const char* faces[] = {
    "Noto Sans CJK SC",
    "Noto Sans CJK",
    "WenQuanYi Micro Hei",
    "Source Han Sans SC",
    "Sans",
    0
  };
  for (int i = 0; faces[i]; ++i) {
    HFONT f = CreateFont(heightPx, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
                         FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         DEFAULT_QUALITY, DEFAULT_PITCH, faces[i]);
    if (f) return f;
  }
  return CreateFont(heightPx, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
                    FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                    DEFAULT_QUALITY, DEFAULT_PITCH, 0);
#endif
}

static void DrawUtf8(HDC hdc, const char* utf8, RECT* rc, UINT format)
{
  if (!utf8) utf8 = "";
#ifdef _WIN32
  int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, 0, 0);
  if (wlen <= 0) return;
  std::vector<wchar_t> w((size_t)wlen);
  MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &w[0], wlen);
  DrawTextW(hdc, &w[0], -1, rc, format);
#else
  DrawText(hdc, utf8, -1, rc, format);
#endif
}

static COLORREF UsageColor(float norm)
{
  int base = 60;
  int range = 195;
  int bright = base + (int)(norm * range);
  if (bright > 255) bright = 255;
  return RGB(bright, (int)(bright * 0.85), 255);
}

static void EnsureGdi()
{
  if (!g_fontNormal) g_fontNormal = CreateUiFont(13, false);
  if (!g_fontBold) g_fontBold = CreateUiFont(13, true);
  if (!g_fontSmall) g_fontSmall = CreateUiFont(11, false);
  if (!g_brBg) g_brBg = CreateSolidBrush(RGB(0x1e, 0x1e, 0x1e));
  if (!g_brRowAlt) g_brRowAlt = CreateSolidBrush(RGB(0x24, 0x24, 0x24));
  if (!g_brHeader) g_brHeader = CreateSolidBrush(RGB(0x2a, 0x2a, 0x2a));
  if (!g_brChipOn) g_brChipOn = CreateSolidBrush(RGB(0x3a, 0x3a, 0x55));
  if (!g_brExpanded) g_brExpanded = CreateSolidBrush(RGB(0x33, 0x33, 0x44));
}

static void ReleaseGdi()
{
#ifdef _WIN32
  if (g_fontNormal) { DeleteObject(g_fontNormal); g_fontNormal = 0; }
  if (g_fontBold) { DeleteObject(g_fontBold); g_fontBold = 0; }
  if (g_fontSmall) { DeleteObject(g_fontSmall); g_fontSmall = 0; }
  if (g_brBg) { DeleteObject(g_brBg); g_brBg = 0; }
  if (g_brRowAlt) { DeleteObject(g_brRowAlt); g_brRowAlt = 0; }
  if (g_brHeader) { DeleteObject(g_brHeader); g_brHeader = 0; }
  if (g_brChipOn) { DeleteObject(g_brChipOn); g_brChipOn = 0; }
  if (g_brExpanded) { DeleteObject(g_brExpanded); g_brExpanded = 0; }
#else
  // SWELL may share stock objects; still delete created ones when available.
  if (g_fontNormal) { DeleteObject(g_fontNormal); g_fontNormal = 0; }
  if (g_fontBold) { DeleteObject(g_fontBold); g_fontBold = 0; }
  if (g_fontSmall) { DeleteObject(g_fontSmall); g_fontSmall = 0; }
  if (g_brBg) { DeleteObject(g_brBg); g_brBg = 0; }
  if (g_brRowAlt) { DeleteObject(g_brRowAlt); g_brRowAlt = 0; }
  if (g_brHeader) { DeleteObject(g_brHeader); g_brHeader = 0; }
  if (g_brChipOn) { DeleteObject(g_brChipOn); g_brChipOn = 0; }
  if (g_brExpanded) { DeleteObject(g_brExpanded); g_brExpanded = 0; }
#endif
}

static int ListTop()
{
  return kTitleH + kSearchH + kChipH;
}

static int ExpandedExtra()
{
  if (g_expanded < 0) return 0;
  return kSimilarHeaderH + (int)g_similar.size() * kSimilarRowH + 4;
}

static int ContentHeight()
{
  int h = (int)g_filtered.size() * kRowH;
  if (g_expanded >= 0) h += ExpandedExtra();
  // folder headers
  if (g_activeChip == kChipFolders) {
    std::string last;
    for (size_t i = 0; i < g_filtered.size(); ++i) {
      const std::string& f = g_plugins[g_filtered[i]].folder;
      if (f != last) {
        h += 18;
        last = f;
      }
    }
  }
  return h;
}

static void DrawButton(HDC hdc, RECT rc, const char* label, bool hot)
{
  HBRUSH br = CreateSolidBrush(hot ? RGB(0x4a, 0x5a, 0x7a) : RGB(0x3a, 0x3a, 0x4a));
  FillRect(hdc, &rc, br);
  DeleteObject(br);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, RGB(0xcc, 0xcc, 0xee));
  SelectObject(hdc, g_fontSmall);
  DrawUtf8(hdc, label, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

struct HitResult {
  enum Kind { None, Chip, Row, TrackBtn, ItemBtn, SimilarTrack, SimilarItem, FolderHeader } kind;
  int index; // filtered index or chip index or similar index
  int pluginIndex;
};

static HitResult HitTest(int x, int y, int clientW, int clientH)
{
  HitResult hr;
  hr.kind = HitResult::None;
  hr.index = -1;
  hr.pluginIndex = -1;

  if (y >= clientH - kFooterH) return hr;

  // chips
  int chipY0 = kTitleH + kSearchH;
  if (y >= chipY0 && y < chipY0 + kChipH) {
    int chipW = std::max(1, (clientW - 4) / kChipCount);
    int idx = (x - 2) / chipW;
    if (idx >= 0 && idx < kChipCount) {
      hr.kind = HitResult::Chip;
      hr.index = idx;
    }
    return hr;
  }

  int listTop = ListTop();
  int listBottom = clientH - kFooterH;
  if (y < listTop || y >= listBottom) return hr;

  int cy = listTop - g_scrollY;
  std::string lastFolder;

  for (int i = 0; i < (int)g_filtered.size(); ++i) {
    int pidx = g_filtered[i];

    if (g_activeChip == kChipFolders) {
      const std::string& f = g_plugins[pidx].folder;
      if (f != lastFolder) {
        if (y >= cy && y < cy + 18) {
          hr.kind = HitResult::FolderHeader;
          hr.index = i;
          return hr;
        }
        cy += 18;
        lastFolder = f;
      }
    }

    int rowBottom = cy + kRowH;
    int extra = (i == g_expanded) ? ExpandedExtra() : 0;

    if (y >= cy && y < rowBottom) {
      // action buttons on the right
      int btnY = cy + (kRowH - kBtnH) / 2;
      RECT itemBtn = { clientW - kPad - kBtnW, btnY,
                       clientW - kPad, btnY + kBtnH };
      RECT trackBtn = { itemBtn.left - 4 - kBtnW, btnY,
                        itemBtn.left - 4, btnY + kBtnH };
      if (x >= trackBtn.left && x < trackBtn.right &&
          y >= trackBtn.top && y < trackBtn.bottom) {
        hr.kind = HitResult::TrackBtn;
        hr.index = i;
        hr.pluginIndex = pidx;
        return hr;
      }
      if (x >= itemBtn.left && x < itemBtn.right &&
          y >= itemBtn.top && y < itemBtn.bottom) {
        hr.kind = HitResult::ItemBtn;
        hr.index = i;
        hr.pluginIndex = pidx;
        return hr;
      }
      hr.kind = HitResult::Row;
      hr.index = i;
      hr.pluginIndex = pidx;
      return hr;
    }

    if (i == g_expanded && y >= rowBottom && y < rowBottom + extra) {
      int simY = rowBottom + kSimilarHeaderH;
      for (int s = 0; s < (int)g_similar.size(); ++s) {
        if (y >= simY && y < simY + kSimilarRowH) {
          int btnY = simY + (kSimilarRowH - kBtnH) / 2;
          RECT itemBtn = { clientW - kPad - kBtnW, btnY,
                           clientW - kPad, btnY + kBtnH };
          RECT trackBtn = { itemBtn.left - 4 - kBtnW, btnY,
                            itemBtn.left - 4, btnY + kBtnH };
          if (x >= trackBtn.left && x < trackBtn.right) {
            hr.kind = HitResult::SimilarTrack;
            hr.index = s;
            hr.pluginIndex = g_similar[s];
            return hr;
          }
          if (x >= itemBtn.left && x < itemBtn.right) {
            hr.kind = HitResult::SimilarItem;
            hr.index = s;
            hr.pluginIndex = g_similar[s];
            return hr;
          }
          // click similar row body: treat as expand that plugin? ignore
          hr.kind = HitResult::None;
          return hr;
        }
        simY += kSimilarRowH;
      }
      return hr;
    }

    cy = rowBottom + extra;
  }
  return hr;
}

static void PaintPanel(HWND hwnd, HDC hdc)
{
  EnsureGdi();
  RECT rc;
  GetClientRect(hwnd, &rc);
  int W = rc.right - rc.left;
  int H = rc.bottom - rc.top;

  FillRect(hdc, &rc, g_brBg);

  // Title
  RECT title = { 0, 0, W, kTitleH };
  FillRect(hdc, &title, g_brHeader);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, RGB(0xcc, 0xcc, 0xcc));
  SelectObject(hdc, g_fontBold);
  RECT titleText = { 8, 0, W - 8, kTitleH };
  DrawUtf8(hdc, "PluginPilot", &titleText, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

  // Chips
  int chipY = kTitleH + kSearchH;
  RECT chipBar = { 0, chipY, W, chipY + kChipH };
  FillRect(hdc, &chipBar, g_brHeader);
  int chipW = std::max(1, (W - 4) / kChipCount);
  for (int i = 0; i < kChipCount; ++i) {
    RECT cr = { 2 + i * chipW, chipY + 3, 2 + (i + 1) * chipW - 2, chipY + kChipH - 3 };
    if (i == g_activeChip)
      FillRect(hdc, &cr, g_brChipOn);
    SetTextColor(hdc, i == g_activeChip ? RGB(0xcc, 0xcc, 0xff) : RGB(0x88, 0x88, 0x88));
    SelectObject(hdc, g_fontSmall);
    DrawUtf8(hdc, kChipLabels[i], &cr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  }

  // List
  int listTop = ListTop();
  int listBottom = H - kFooterH;
#ifdef _WIN32
  HRGN clip = CreateRectRgn(0, listTop, W, listBottom);
  SelectClipRgn(hdc, clip);
#else
  // SWELL has no CreateRectRgn; rows already skip when outside list bounds.
  (void)listTop;
#endif

  int cy = listTop - g_scrollY;
  std::string lastFolder;

  for (int i = 0; i < (int)g_filtered.size(); ++i) {
    int pidx = g_filtered[i];
    const PluginEntry& p = g_plugins[pidx];

    if (g_activeChip == kChipFolders) {
      if (p.folder != lastFolder) {
        RECT fr = { 0, cy, W, cy + 18 };
        FillRect(hdc, &fr, g_brHeader);
        SetTextColor(hdc, RGB(0xaa, 0xaa, 0x88));
        SelectObject(hdc, g_fontSmall);
        RECT ft = { 8, cy, W - 8, cy + 18 };
        DrawUtf8(hdc, p.folder.c_str(), &ft, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        cy += 18;
        lastFolder = p.folder;
      }
    }

    bool expanded = (i == g_expanded);
    RECT row = { 0, cy, W, cy + kRowH };
    if (row.bottom < listTop || row.top > listBottom) {
      cy += kRowH + (expanded ? ExpandedExtra() : 0);
      continue;
    }

    FillRect(hdc, &row, expanded ? g_brExpanded : ((i % 2) ? g_brRowAlt : g_brBg));

    float norm = g_maxUsage > 0 ? (float)EffectiveUsage(p) / (float)g_maxUsage : 0.0f;
    COLORREF uc = UsageColor(norm);
    SetTextColor(hdc, uc);
    SelectObject(hdc, g_fontNormal);

    int rightReserve = kPad + kBtnW + 4 + kBtnW + 4 + kBarW + 4;
    RECT nameRc = { 8, cy, W - rightReserve, cy + kRowH };
    DrawUtf8(hdc, p.name.c_str(), &nameRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // usage bar
    int barX = W - kPad - kBtnW - 4 - kBtnW - 4 - kBarW;
    int barH = kRowH - 12;
    int barY = cy + 6;
    HBRUSH barBg = CreateSolidBrush(RGB(0x33, 0x33, 0x33));
    RECT bb = { barX, barY, barX + kBarW, barY + barH };
    FillRect(hdc, &bb, barBg);
    DeleteObject(barBg);
    int fillW = (int)(norm * kBarW);
    if (fillW > 0) {
      HBRUSH barFg = CreateSolidBrush(uc);
      RECT bf = { barX, barY, barX + fillW, barY + barH };
      FillRect(hdc, &bf, barFg);
      DeleteObject(barFg);
    }

    // buttons 轨道 / Item
    int btnY = cy + (kRowH - kBtnH) / 2;
    RECT itemBtn = { W - kPad - kBtnW, btnY, W - kPad, btnY + kBtnH };
    RECT trackBtn = { itemBtn.left - 4 - kBtnW, btnY, itemBtn.left - 4, btnY + kBtnH };
    DrawButton(hdc, trackBtn, "\xe8\xbd\xa8\xe9\x81\x93", false); // 轨道
    DrawButton(hdc, itemBtn, "Item", false);

    cy += kRowH;

    if (expanded) {
      RECT simArea = { 0, cy, W, cy + ExpandedExtra() };
      HBRUSH simBr = CreateSolidBrush(RGB(0x2a, 0x2a, 0x3a));
      FillRect(hdc, &simArea, simBr);
      DeleteObject(simBr);

      SetTextColor(hdc, RGB(0x88, 0x88, 0x99));
      SelectObject(hdc, g_fontSmall);
      RECT sh = { 12, cy, W - 8, cy + kSimilarHeaderH };
      const char* similarLabel = g_similarityApprox
        ? "\xe7\x9b\xb8\xe8\xbf\x91\xe6\x8e\xa8\xe8\x8d\x90\xef\xbc\x88\xe5\x8e\x82\xe5\x95\x86/\xe5\x90\x8d\xe7\xa7\xb0\xef\xbc\x89" // 相近推荐（厂商/名称）
        : "\xe7\x9b\xb8\xe8\xbf\x91\xe6\x8e\xa8\xe8\x8d\x90"; // 相近推荐
      DrawUtf8(hdc, similarLabel, &sh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

      int sy = cy + kSimilarHeaderH;
      for (size_t s = 0; s < g_similar.size(); ++s) {
        const PluginEntry& sp = g_plugins[g_similar[s]];
        SetTextColor(hdc, RGB(0xaa, 0xaa, 0xcc));
        SelectObject(hdc, g_fontSmall);
        RECT nr = { 16, sy, W - rightReserve, sy + kSimilarRowH };
        std::string line = std::string("\xe2\x80\xa2 ") + sp.name;
        DrawUtf8(hdc, line.c_str(), &nr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        int sbtnY = sy + (kSimilarRowH - kBtnH) / 2;
        RECT sItem = { W - kPad - kBtnW, sbtnY, W - kPad, sbtnY + kBtnH };
        RECT sTrack = { sItem.left - 4 - kBtnW, sbtnY, sItem.left - 4, sbtnY + kBtnH };
        DrawButton(hdc, sTrack, "\xe8\xbd\xa8\xe9\x81\x93", false);
        DrawButton(hdc, sItem, "Item", false);
        sy += kSimilarRowH;
      }
      cy += ExpandedExtra();
    }
  }

#ifdef _WIN32
  SelectClipRgn(hdc, 0);
  DeleteObject(clip);
#endif

  // Footer
  RECT footer = { 0, H - kFooterH, W, H };
  FillRect(hdc, &footer, g_brHeader);
  SetTextColor(hdc, RGB(0x88, 0x88, 0x88));
  SelectObject(hdc, g_fontSmall);
  RECT ft = { 8, H - kFooterH, W - 8, H };
  const char* footerText = g_statusMsg.empty()
    ? "\xe6\x8b\x96\xe5\x88\xb0\xe8\xbd\xa8\xe9\x81\x93\xe6\x88\x96 Item \xe4\xb8\x8a\xe5\x8d\xb3\xe5\x8f\xaf\xe6\x8f\x92\xe5\x85\xa5" // 拖到轨道或 Item 上即可插入
    : g_statusMsg.c_str();
  DrawUtf8(hdc, footerText, &ft, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void LayoutChildren(HWND hwnd)
{
  if (!g_hwndSearch) return;
  RECT rc;
  GetClientRect(hwnd, &rc);
  MoveWindow(g_hwndSearch, 4, kTitleH + 1, rc.right - 8, kSearchH - 2, TRUE);
}

static void SetSearchPlaceholder()
{
  // Placeholder drawn when empty via cue banner on Windows; otherwise status/footer.
#ifdef _WIN32
  if (g_hwndSearch) {
    // UTF-16 cue: 搜索插件、厂商或类别
    const wchar_t* cue =
      L"\x641c\x7d22\x63d2\x4ef6\x3001\x5382\x5546\x6216\x7c7b\x522b";
    SendMessageW(g_hwndSearch, 0x1501 /*EM_SETCUEBANNER*/, TRUE, (LPARAM)cue);
  }
#else
  // SWELL may not support cue banner; leave empty and rely on footer/hint.
  (void)0;
#endif
}

// ---------------------------------------------------------------------------
// Window proc
// ---------------------------------------------------------------------------

static bool PointInPanelScreen(int sx, int sy)
{
  if (!g_hwndPanel) return false;
  RECT wr;
  GetWindowRect(g_hwndPanel, &wr);
  return sx >= wr.left && sx < wr.right && sy >= wr.top && sy < wr.bottom;
}

static LRESULT CALLBACK PanelWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
  switch (msg) {
  case WM_CREATE:
  case WM_INITDIALOG: {
    EnsureGdi();
#ifdef _WIN32
    if (msg == WM_CREATE) {
      g_hwndSearch = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        4, kTitleH + 1, 100, kSearchH - 2,
        hwnd, (HMENU)(intptr_t)kIdSearch, (HINSTANCE)g_hInstance, 0);
    }
#else
    g_hwndSearch = GetDlgItem(hwnd, kIdSearch);
#endif
    if (g_hwndSearch && g_fontNormal)
      SendMessage(g_hwndSearch, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
    SetSearchPlaceholder();
    RefreshPluginList();
    RebuildFiltered();
    LayoutChildren(hwnd);
    if (msg == WM_INITDIALOG) return TRUE;
    return 0;
  }
  case WM_SIZE:
    LayoutChildren(hwnd);
    InvalidateRect(hwnd, 0, FALSE);
    return 0;
  case WM_ERASEBKGND:
    return 1;
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    PaintPanel(hwnd, hdc);
    EndPaint(hwnd, &ps);
    return 0;
  }
  case WM_COMMAND:
    if (LOWORD(wParam) == kIdSearch && HIWORD(wParam) == EN_CHANGE) {
      RebuildFiltered();
      InvalidateRect(hwnd, 0, FALSE);
      return 0;
    }
    break;
  case WM_LBUTTONDOWN: {
    int x = GET_X_LPARAM(lParam);
    int y = GET_Y_LPARAM(lParam);
    RECT rc; GetClientRect(hwnd, &rc);
    HitResult hr = HitTest(x, y, rc.right, rc.bottom);
    SetFocus(hwnd);

    if (hr.kind == HitResult::Chip) {
      g_activeChip = hr.index;
      RebuildFiltered();
      g_statusMsg.clear();
      InvalidateRect(hwnd, 0, FALSE);
      return 0;
    }
    if (hr.kind == HitResult::TrackBtn || hr.kind == HitResult::SimilarTrack) {
      InsertWithUndo(hr.pluginIndex, false);
      return 0;
    }
    if (hr.kind == HitResult::ItemBtn || hr.kind == HitResult::SimilarItem) {
      InsertWithUndo(hr.pluginIndex, true);
      return 0;
    }
    if (hr.kind == HitResult::Row) {
      // toggle expand
      if (g_expanded == hr.index) {
        g_expanded = -1;
        g_similar.clear();
      } else {
        g_expanded = hr.index;
        FindSimilar(hr.pluginIndex, 4);
      }
      // arm drag
      g_dragArmed = true;
      g_dragging = false;
      g_dragPlugin = hr.pluginIndex;
      g_dragStart.x = x;
      g_dragStart.y = y;
      SetCapture(hwnd);
      InvalidateRect(hwnd, 0, FALSE);
      return 0;
    }
    return 0;
  }
  case WM_MOUSEMOVE: {
    if ((wParam & MK_LBUTTON) && g_dragArmed && g_dragPlugin >= 0) {
      int x = GET_X_LPARAM(lParam);
      int y = GET_Y_LPARAM(lParam);
      int dx = x - g_dragStart.x;
      int dy = y - g_dragStart.y;
      if (!g_dragging && (dx * dx + dy * dy > 36)) {
        g_dragging = true;
        SetCursor(LoadCursor(0, IDC_HAND));
      }
    }
    return 0;
  }
  case WM_LBUTTONUP: {
    if (g_dragging && g_dragPlugin >= 0) {
      POINT pt;
      GetCursorPos(&pt);
      if (!PointInPanelScreen(pt.x, pt.y))
        DropAtScreenPoint(g_dragPlugin, pt.x, pt.y);
    }
    g_dragging = false;
    g_dragArmed = false;
    g_dragPlugin = -1;
    ReleaseCapture();
    return 0;
  }
  case WM_MOUSEWHEEL: {
    int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    RECT rc; GetClientRect(hwnd, &rc);
    int listH = rc.bottom - ListTop() - kFooterH;
    int maxScroll = std::max(0, ContentHeight() - listH);
    g_scrollY -= delta / 2;
    if (g_scrollY < 0) g_scrollY = 0;
    if (g_scrollY > maxScroll) g_scrollY = maxScroll;
    InvalidateRect(hwnd, 0, FALSE);
    return 0;
  }
  case WM_DESTROY:
    g_hwndSearch = 0;
    g_hwndPanel = 0;
    g_panelVisible = false;
    return 0;
  case WM_CLOSE:
    PluginPilot_Toggle(); // hide via toggle
    return 0;
  }
  return DefWindowProc(hwnd, msg, wParam, lParam);
}

#ifndef _WIN32
// Dialog proc wrapper (SWELL CreateDialog)
static INT_PTR WINAPI PanelDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
  LRESULT r = PanelWndProc(hwnd, msg, wParam, lParam);
  if (msg == WM_INITDIALOG) return TRUE;
  if (msg == WM_CLOSE) return TRUE;
  return r;
}
#endif

static bool RegisterPanelClass()
{
  static bool registered = false;
  if (registered) return true;
#ifdef _WIN32
  WNDCLASSW wc;
  memset(&wc, 0, sizeof(wc));
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = PanelWndProc;
  wc.hInstance = (HINSTANCE)g_hInstance;
  wc.hCursor = LoadCursor(0, IDC_ARROW);
  wc.hbrBackground = 0;
  wc.lpszClassName = L"enz_PluginPilotPanel";
  RegisterClassW(&wc);
#else
  // Dialog resource registered via pluginpilot_swell_dlg.cpp
#endif
  registered = true;
  return true;
}

static void ShowPanel()
{
  if (g_hwndPanel && IsWindow(g_hwndPanel)) {
    ShowWindow(g_hwndPanel, SW_SHOW);
    if (PP_DockWindowActivate) PP_DockWindowActivate(g_hwndPanel);
    g_panelVisible = true;
    RefreshPluginList();
    RebuildFiltered();
    InvalidateRect(g_hwndPanel, 0, FALSE);
    return;
  }

  RegisterPanelClass();
  HWND parent = g_mainHwnd ? g_mainHwnd : (PP_GetMainHwnd ? PP_GetMainHwnd() : 0);

#ifdef _WIN32
  g_hwndPanel = CreateWindowExW(
    0, L"enz_PluginPilotPanel", L"PluginPilot",
    WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
    0, 0, 240, 480,
    parent, 0, (HINSTANCE)g_hInstance, 0);
#else
  g_hwndPanel = CreateDialogParam(g_hInstance, MAKEINTRESOURCE(2001), parent, PanelDlgProc, 0);
#endif

  if (!g_hwndPanel) return;

  if (PP_DockWindowAddEx)
    PP_DockWindowAddEx(g_hwndPanel, "PluginPilot", kDockIdent, true);
  ShowWindow(g_hwndPanel, SW_SHOW);
  if (PP_DockWindowActivate) PP_DockWindowActivate(g_hwndPanel);
  g_panelVisible = true;
}

static void HidePanel()
{
  if (!g_hwndPanel) {
    g_panelVisible = false;
    return;
  }
  if (PP_DockWindowRemove) PP_DockWindowRemove(g_hwndPanel);
  DestroyWindow(g_hwndPanel);
  g_hwndPanel = 0;
  g_hwndSearch = 0;
  g_panelVisible = false;
}

// ---------------------------------------------------------------------------
// Menu hook — menuidstr "Main extensions" (confirmed via REAPER extension docs)
// ---------------------------------------------------------------------------

static void MenuHook(const char* menuidstr, HMENU menu, int flag)
{
  if (!menuidstr || !menu) return;
  if (strcmp(menuidstr, "Main extensions") != 0) return;
  if (flag != 0) return; // only when default menu is initialized
  if (!g_cmdShowPanel) return;

  // Separator then PluginPilot item
  InsertMenu(menu, -1, MF_BYPOSITION | MF_SEPARATOR, 0, NULL);
  InsertMenu(menu, -1, MF_BYPOSITION | MF_STRING, (UINT_PTR)g_cmdShowPanel, "PluginPilot");
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool PluginPilot_Init(reaper_plugin_info_t* rec, REAPER_PLUGIN_HINSTANCE hInstance)
{
  if (!rec || !rec->GetFunc) return false;
  g_hInstance = hInstance;
  g_mainHwnd = rec->hwnd_main;

#define PPGET(name, dest) *(void**)&(dest) = rec->GetFunc(#name)
  PPGET(plugin_register, PP_plugin_register);
  PPGET(Undo_BeginBlock, PP_Undo_BeginBlock);
  PPGET(Undo_EndBlock, PP_Undo_EndBlock);
  PPGET(EnumInstalledFX, PP_EnumInstalledFX);
  PPGET(TrackFX_AddByName, PP_TrackFX_AddByName);
  PPGET(TakeFX_AddByName, PP_TakeFX_AddByName);
  PPGET(GetSelectedTrack, PP_GetSelectedTrack);
  PPGET(CountSelectedMediaItems, PP_CountSelectedMediaItems);
  PPGET(GetSelectedMediaItem, PP_GetSelectedMediaItem);
  PPGET(GetActiveTake, PP_GetActiveTake);
  PPGET(GetItemFromPoint, PP_GetItemFromPoint);
  PPGET(GetThingFromPoint, PP_GetThingFromPoint);
  PPGET(DockWindowAddEx, PP_DockWindowAddEx);
  PPGET(DockWindowRemove, PP_DockWindowRemove);
  PPGET(DockWindowActivate, PP_DockWindowActivate);
  PPGET(AddExtensionsMainMenu, PP_AddExtensionsMainMenu);
  PPGET(GetMainHwnd, PP_GetMainHwnd);
  PPGET(GetExtState, PP_GetExtState);
  PPGET(SetExtState, PP_SetExtState);
  PPGET(HasExtState, PP_HasExtState);
  PPGET(GetResourcePath, PP_GetResourcePath);
#undef PPGET

  if (!PP_plugin_register) return false;

  // Register show/hide action (appears in Action List; assign any shortcut)
  g_cmdShowPanel = PP_plugin_register("command_id", (void*)"enz_PluginPilot_ShowPanel");
  if (!g_cmdShowPanel) return false;

  static gaccel_register_t accel;
  memset(&accel, 0, sizeof(accel));
  accel.accel.cmd = (WORD)g_cmdShowPanel;
  accel.desc = "enz_PluginPilot: show/hide panel";
  PP_plugin_register("gaccel", &accel);

  PP_plugin_register("hookcustommenu", (void*)MenuHook);
  if (PP_AddExtensionsMainMenu)
    PP_AddExtensionsMainMenu();

  return true;
}

void PluginPilot_Shutdown()
{
  HidePanel();
  ReleaseGdi();
}

void PluginPilot_Toggle()
{
  if (g_panelVisible && g_hwndPanel && IsWindow(g_hwndPanel))
    HidePanel();
  else
    ShowPanel();
}

bool PluginPilot_IsVisible()
{
  return g_panelVisible && g_hwndPanel && IsWindow(g_hwndPanel);
}

int PluginPilot_GetCommandId()
{
  return g_cmdShowPanel;
}

int PluginPilot_ToggleState(int command_id)
{
  if (command_id != g_cmdShowPanel) return -1;
  return PluginPilot_IsVisible() ? 1 : 0;
}
