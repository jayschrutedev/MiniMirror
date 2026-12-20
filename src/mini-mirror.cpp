// Mini Mirror - OBS source for the Meta Quest Link compositor image
// Copyright (C) 2026 Jay Schrute
//
// This program is free software; you can redistribute it and/or modify it under the terms of the
// GNU General Public License as published by the Free Software Foundation; either version 2 of the
// License, or (at your option) any later version. See LICENSE.
//
// Mini Mirror talks to the Meta Link runtime (LibOVRRT64_1.dll) at run time. It contains no Meta
// SDK code. The image is fetched through internal, undocumented runtime functions (the same ones
// Meta's own Oculus Mirror tool uses); they may change with any Meta update.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#include <d3d11.h>
#include <dxgi.h>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <thread>
#include <mutex>
#include <deque>
#include <vector>
#include <string>
#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <obs-module.h>
#include <graphics/vec4.h>
#include "version.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("mini-mirror", "en-US")
OBS_MODULE_AUTHOR("Jay Schrute")
#define T(key) obs_module_text(key)

static const char* kRepoReleases = "https://github.com/jayschrutedev/MiniMirror/releases/latest";

// ------------------------------------------------------------------------------------------------
// Minimal runtime interface (layouts per the public LibOVR C API, written from scratch)
// ------------------------------------------------------------------------------------------------
typedef int32_t ovrResult;
typedef struct ovrHmdStruct* ovrSession;
struct OvrInitParams { uint32_t Flags; uint32_t RequestedMinorVersion; void* LogCallback; uintptr_t UserData; uint32_t ConnectionTimeoutMS; uint32_t Pad; };
struct OvrLuid { char Reserved[8]; };
struct OvrSessionStatus { char IsVisible, HmdPresent, HmdMounted, DisplayLost, ShouldQuit, ShouldRecenter, HasInputFocus, OverlayPresent, DepthRequested; char Pad[23]; };
struct OvrErrorInfo { ovrResult Result; char ErrorString[1024]; };

enum : uint32_t { kInitRequestVersion = 0x4, kInitInvisible = 0x10, kRequestedMinor = 64 };
enum : uint32_t { kOptPostDistortion = 0x1, kOptLeftEye = 0x2, kOptRightEye = 0x4, kOptGuardian = 0x8, kOptNotifications = 0x10, kOptSystemGui = 0x20 };
enum : uint32_t { kFormatRGBA8sRGB = 5 };
static const ovrResult kTimeout = -1003;

struct CaptureDesc {  // internal capture descriptor, 0x40 bytes
  uint32_t unk0, format; int32_t width, height; uint32_t miscFlags, mirrorOptions;
  uint8_t rest[0x40 - 24];
};

struct OvrApi {
  HMODULE dll = nullptr;
  ovrResult (*Initialize)(const OvrInitParams*) = nullptr;
  void (*Shutdown)() = nullptr;
  ovrResult (*Create)(ovrSession*, OvrLuid*) = nullptr;
  void (*Destroy)(ovrSession) = nullptr;
  ovrResult (*GetSessionStatus)(ovrSession, OvrSessionStatus*) = nullptr;
  void (*GetLastErrorInfo)(OvrErrorInfo*) = nullptr;
  const char* (*GetVersionString)() = nullptr;
  ovrResult (*Lookup)(const char*, void**) = nullptr;
  // internal capture functions
  ovrResult (*CapCreate)(ovrSession, IUnknown*, const void*, int, void**) = nullptr;
  ovrResult (*CapSubmit)(ovrSession, void*) = nullptr;
  ovrResult (*CapWait)(ovrSession, void*, unsigned, void**) = nullptr;
  ovrResult (*CapGetTex)(ovrSession, void*, const IID*, void**) = nullptr;
  ovrResult (*CapDestroy)(ovrSession, void*) = nullptr;
};
static OvrApi g_ovr;

// ------------------------------------------------------------------------------------------------
// Event log (last messages, for the diagnostics button)
// ------------------------------------------------------------------------------------------------
static std::mutex g_evMtx;
static std::deque<std::string> g_events;

static void Event(int level, const char* fmt, ...) {
  char buf[1024];
  va_list a; va_start(a, fmt); vsnprintf(buf, sizeof(buf), fmt, a); va_end(a);
  blog(level, "[Mini Mirror] %s", buf);
  SYSTEMTIME t; GetLocalTime(&t);
  char line[1100]; snprintf(line, sizeof(line), "%02d:%02d:%02d %s", t.wHour, t.wMinute, t.wSecond, buf);
  std::lock_guard<std::mutex> lk(g_evMtx);
  g_events.push_back(line);
  while (g_events.size() > 20) g_events.pop_front();
}
#define LOGI(...) Event(LOG_INFO, __VA_ARGS__)
#define LOGW(...) Event(LOG_WARNING, __VA_ARGS__)

// ------------------------------------------------------------------------------------------------
// Runtime loading
// ------------------------------------------------------------------------------------------------
static bool LoadRuntime() {
  if (g_ovr.dll) return true;
  std::vector<std::wstring> dirs;
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Oculus VR, LLC\\Oculus", 0, KEY_READ | KEY_WOW64_32KEY, &key) == ERROR_SUCCESS) {
    wchar_t base[MAX_PATH] = {}; DWORD len = sizeof(base);
    if (RegGetValueW(key, nullptr, L"Base", RRF_RT_REG_SZ, nullptr, base, &len) == ERROR_SUCCESS && base[0]) {
      std::wstring b = base; if (b.back() != L'\\') b += L'\\';
      dirs.push_back(b + L"Support\\oculus-runtime\\");
    }
    RegCloseKey(key);
  }
  dirs.push_back(L"C:\\Program Files\\Meta Horizon\\Support\\oculus-runtime\\");
  dirs.push_back(L"C:\\Program Files\\Oculus\\Support\\oculus-runtime\\");
  for (auto& d : dirs) {
    std::wstring p = d + L"LibOVRRT64_1.dll";
    HMODULE h = LoadLibraryExW(p.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) continue;
    auto get = [&](const char* n) { return (void*)GetProcAddress(h, n); };
    g_ovr.Initialize = (decltype(g_ovr.Initialize))get("ovr_Initialize");
    g_ovr.Shutdown = (decltype(g_ovr.Shutdown))get("ovr_Shutdown");
    g_ovr.Create = (decltype(g_ovr.Create))get("ovr_Create");
    g_ovr.Destroy = (decltype(g_ovr.Destroy))get("ovr_Destroy");
    g_ovr.GetSessionStatus = (decltype(g_ovr.GetSessionStatus))get("ovr_GetSessionStatus");
    g_ovr.GetLastErrorInfo = (decltype(g_ovr.GetLastErrorInfo))get("ovr_GetLastErrorInfo");
    g_ovr.GetVersionString = (decltype(g_ovr.GetVersionString))get("ovr_GetVersionString");
    g_ovr.Lookup = (decltype(g_ovr.Lookup))get("ovr_Lookup");
    if (g_ovr.Initialize && g_ovr.Shutdown && g_ovr.Create && g_ovr.Destroy && g_ovr.GetSessionStatus &&
        g_ovr.GetLastErrorInfo && g_ovr.Lookup) {
      g_ovr.dll = h;
      LOGI("Meta Link runtime found: %ls", p.c_str());
      return true;
    }
    FreeLibrary(h);
    g_ovr = OvrApi();
  }
  return false;
}

static bool LookupCapture() {
  if (!g_ovr.Lookup) return false;
  g_ovr.Lookup("ovri_CreateCaptureBuffersD3D11", (void**)&g_ovr.CapCreate);
  g_ovr.Lookup("ovri_SubmitCaptureBuffers", (void**)&g_ovr.CapSubmit);
  g_ovr.Lookup("ovri_WaitForCaptureBuffers", (void**)&g_ovr.CapWait);
  g_ovr.Lookup("ovri_GetCaptureBufferTextureD3D11", (void**)&g_ovr.CapGetTex);
  g_ovr.Lookup("ovri_DestroyCaptureBuffers", (void**)&g_ovr.CapDestroy);
  return g_ovr.CapCreate && g_ovr.CapSubmit && g_ovr.CapWait && g_ovr.CapGetTex && g_ovr.CapDestroy;
}

static std::string OvrError() {
  OvrErrorInfo e = {};
  if (g_ovr.GetLastErrorInfo) g_ovr.GetLastErrorInfo(&e);
  char b[1200]; snprintf(b, sizeof(b), "%d %s", e.Result, e.ErrorString);
  return b;
}

// ------------------------------------------------------------------------------------------------
// Shared capture (one capture for all Mini Mirror sources)
// ------------------------------------------------------------------------------------------------
enum class Status { Idle, NoRuntime, WaitingLink, Incompatible, WaitingFrame, Running, GpuMismatch, Error, Black };

struct CaptureCfg {
  int width = 1280, height = 720; uint32_t options = kOptRightEye | kOptSystemGui; bool combined = false;
  bool operator==(const CaptureCfg& o) const { return width == o.width && height == o.height && options == o.options && combined == o.combined; }
  bool operator!=(const CaptureCfg& o) const { return !(*this == o); }
};

struct MiniMirror;

struct Capture {
  std::mutex mtx;
  std::vector<MiniMirror*> active;   // visible sources; front() decides the capture settings
  CaptureCfg cfg;
  std::thread worker;
  std::atomic<bool> stop{false};
  std::atomic<bool> reconnect{false};  // set by the "Reconnect" button
  bool running = false;
  // published by the worker (under mtx)
  HANDLE shared = nullptr; uint64_t serial = 0; int texW = 0, texH = 0; CaptureCfg texCfg;
  Status status = Status::Idle; std::string runtimeVersion; std::string lastError;
  std::atomic<uint64_t> frames{0};
};
static Capture g_cap;

static LUID g_obsLuid = {}; static bool g_obsLuidValid = false;

static void SetStatus(Status s, const std::string& err = std::string()) {
  std::lock_guard<std::mutex> lk(g_cap.mtx);
  g_cap.status = s;
  if (!err.empty()) g_cap.lastError = err;
}

static void SleepUnlessStopped(int ms) {
  for (int i = 0; i < ms / 50 && !g_cap.stop; ++i) Sleep(50);
}

static void CaptureThread(CaptureCfg cfg) {
  while (!g_cap.stop) {
    if (!LoadRuntime()) { SetStatus(Status::NoRuntime); SleepUnlessStopped(5000); continue; }

    OvrInitParams ip = {}; ip.Flags = kInitInvisible | kInitRequestVersion; ip.RequestedMinorVersion = kRequestedMinor;
    if (g_ovr.Initialize(&ip) < 0) { SetStatus(Status::WaitingLink); SleepUnlessStopped(2000); continue; }
    ovrSession session = nullptr; OvrLuid luid = {};
    if (g_ovr.Create(&session, &luid) < 0) { g_ovr.Shutdown(); SetStatus(Status::WaitingLink); SleepUnlessStopped(2000); continue; }
    std::string rv = g_ovr.GetVersionString ? g_ovr.GetVersionString() : "?";
    { std::lock_guard<std::mutex> lk(g_cap.mtx); g_cap.runtimeVersion = rv; }
    LOGI("Connected to Meta Link runtime %s", rv.c_str());

    bool fatal = false;
    if (!LookupCapture()) {
      SetStatus(Status::Incompatible, "internal capture functions not found");
      LOGW("This Meta Link version does not provide the capture functions Mini Mirror needs.");
      fatal = true;
    }
    if (!fatal && g_obsLuidValid && memcmp(&luid, &g_obsLuid, sizeof(LUID)) != 0) {
      SetStatus(Status::GpuMismatch);
      LOGW("OBS and Meta Link run on different graphics cards.");
      fatal = true;
    }

    ID3D11Device* dev = nullptr; ID3D11DeviceContext* ctx = nullptr;
    void* handle = nullptr; ID3D11Texture2D* shared = nullptr;
    if (!fatal) {
      IDXGIFactory1* fac = nullptr; IDXGIAdapter1* adapter = nullptr;
      CreateDXGIFactory1(IID_PPV_ARGS(&fac));
      for (UINT i = 0; fac && fac->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 ad; adapter->GetDesc1(&ad);
        if (memcmp(&ad.AdapterLuid, &luid, sizeof(LUID)) == 0) break;
        adapter->Release(); adapter = nullptr;
      }
      D3D11CreateDevice(adapter, adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                        nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
      if (adapter) adapter->Release();
      if (fac) fac->Release();
      if (!dev) { SetStatus(Status::Error, "D3D11 device"); fatal = true; }
    }
    if (!fatal) {
      CaptureDesc cd = {};
      cd.format = kFormatRGBA8sRGB;
      cd.width = cfg.combined ? cfg.width * 2 : cfg.width;
      cd.height = cfg.height;
      cd.mirrorOptions = cfg.options;
      if (g_ovr.CapCreate(session, dev, &cd, 2, &handle) < 0 || !handle) {
        std::string e = OvrError();
        LOGW("Creating the capture failed: %s", e.c_str());
        SetStatus(Status::Incompatible, e);
        fatal = true;
      } else {
        g_ovr.CapSubmit(session, handle);
        SetStatus(Status::WaitingFrame);
      }
    }

    int skip = 10;  // first frames are often black
    int timeouts = 0;
    int prevPresent = -1;
    // black image watchdog: every 30 frames three rows are copied to a small staging texture and read back
    // one check later (no GPU stall). A capture that stays black for 5 s is rebuilt (e.g. after switching
    // between Link cable and Air Link while OBS was open).
    static ULONGLONG lastBlackReconnect = 0;
    ID3D11Texture2D* probe = nullptr; bool probePending = false; int probeCounter = 0;
    ULONGLONG blackSince = 0;
    g_cap.reconnect = false;
    while (!fatal && !g_cap.stop) {
      if (g_cap.reconnect.exchange(false)) { LOGI("Reconnect requested"); break; }
      OvrSessionStatus ss = {};
      if (g_ovr.GetSessionStatus(session, &ss) < 0 || ss.ShouldQuit || ss.DisplayLost) {
        LOGI("Meta Link session ended, reconnecting");
        break;
      }
      int present = ss.HmdPresent ? 1 : 0;
      if (prevPresent == 1 && present == 0) { LOGI("Headset disconnected"); SetStatus(Status::WaitingLink); }
      if (prevPresent == 0 && present == 1) { LOGI("Headset connected again, reconnecting"); prevPresent = present; break; }
      prevPresent = present;
      void* frame = nullptr;
      ovrResult r = g_ovr.CapWait(session, handle, 100, &frame);
      if (r == kTimeout) {
        if (++timeouts == 30) SetStatus(Status::WaitingFrame);  // ~3 s without image (headset asleep?)
        continue;
      }
      if (r < 0 || !frame) { std::string e = OvrError(); LOGW("Waiting for an image failed: %s", e.c_str()); SetStatus(Status::Error, e); break; }
      timeouts = 0;

      ID3D11Texture2D* tex = nullptr;
      if (g_ovr.CapGetTex(session, frame, &__uuidof(ID3D11Texture2D), (void**)&tex) >= 0 && tex) {
        if (skip > 0) { skip--; }
        else {
          D3D11_TEXTURE2D_DESC d; tex->GetDesc(&d);
          if (!shared) {
            D3D11_TEXTURE2D_DESC sd = d;
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; sd.MipLevels = 1; sd.ArraySize = 1; sd.SampleDesc.Count = 1;
            sd.Usage = D3D11_USAGE_DEFAULT; sd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            sd.CPUAccessFlags = 0; sd.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
            if (SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &shared))) {
              IDXGIResource* res = nullptr; HANDLE h = nullptr;
              if (SUCCEEDED(shared->QueryInterface(IID_PPV_ARGS(&res)))) { res->GetSharedHandle(&h); res->Release(); }
              std::lock_guard<std::mutex> lk(g_cap.mtx);
              g_cap.shared = h; g_cap.serial++; g_cap.texW = (int)d.Width; g_cap.texH = (int)d.Height; g_cap.texCfg = cfg;
              LOGI("Delivering %ux%u", d.Width, d.Height);
            }
          }
          if (shared) {
            ctx->CopyResource(shared, tex);
            bool black = false, checked = false;
            if (++probeCounter >= 30) {
              probeCounter = 0;
              if (!probe) {
                D3D11_TEXTURE2D_DESC pd = {};
                pd.Width = d.Width; pd.Height = 3; pd.MipLevels = 1; pd.ArraySize = 1;
                pd.Format = DXGI_FORMAT_R8G8B8A8_UNORM; pd.SampleDesc.Count = 1;
                pd.Usage = D3D11_USAGE_STAGING; pd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                dev->CreateTexture2D(&pd, nullptr, &probe);
              }
              if (probe && probePending) {
                D3D11_MAPPED_SUBRESOURCE m;
                if (SUCCEEDED(ctx->Map(probe, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
                  unsigned maxv = 0;
                  for (int row = 0; row < 3; ++row) {
                    const uint8_t* px = (const uint8_t*)m.pData + row * m.RowPitch;
                    for (UINT x = 0; x < d.Width; x += 4) {
                      maxv = std::max<unsigned>(maxv, std::max(px[x * 4], std::max(px[x * 4 + 1], px[x * 4 + 2])));
                    }
                  }
                  ctx->Unmap(probe, 0);
                  checked = true; black = maxv < 4;
                  probePending = false;
                }
              }
              if (probe && !probePending) {
                for (UINT row = 0; row < 3; ++row) {
                  UINT y = d.Height * (row + 1) / 4;
                  D3D11_BOX box = {0, y, 0, d.Width, y + 1, 1};
                  ctx->CopySubresourceRegion(probe, 0, 0, row, 0, shared, 0, &box);
                }
                probePending = true;
              }
            }
            ctx->Flush();
            g_cap.frames++;
            ULONGLONG now = GetTickCount64();
            if (checked) {
              if (!black) blackSince = 0;
              else if (!blackSince) blackSince = now;
            }
            bool isBlack = blackSince && now - blackSince >= 2000;
            {
              std::lock_guard<std::mutex> lk(g_cap.mtx);
              g_cap.status = isBlack ? Status::Black : Status::Running;
            }
            if (blackSince && now - blackSince >= 5000 && now - lastBlackReconnect >= 30000) {
              lastBlackReconnect = now;
              LOGW("Image has been black for 5 s, rebuilding the capture");
              tex->Release(); tex = nullptr;
              break;
            }
          }
        }
        tex->Release();
      }
      g_ovr.CapSubmit(session, handle);
    }
    if (probe) probe->Release();

    {
      std::lock_guard<std::mutex> lk(g_cap.mtx);
      g_cap.shared = nullptr; g_cap.serial++; g_cap.texW = g_cap.texH = 0;
    }
    if (handle) g_ovr.CapDestroy(session, handle);
    if (shared) shared->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    g_ovr.Destroy(session);
    g_ovr.Shutdown();
    SleepUnlessStopped(fatal ? 5000 : 1000);
  }
}

// Called with g_cap.mtx NOT held.
static void StopCapture() {
  g_cap.stop = true;
  if (g_cap.worker.joinable()) g_cap.worker.join();
  std::lock_guard<std::mutex> lk(g_cap.mtx);
  g_cap.running = false;
  g_cap.shared = nullptr; g_cap.serial++; g_cap.texW = g_cap.texH = 0;
  g_cap.status = Status::Idle;
}
static void StartCapture(const CaptureCfg& cfg) {
  {
    std::lock_guard<std::mutex> lk(g_cap.mtx);
    g_cap.cfg = cfg; g_cap.running = true; g_cap.frames = 0;
  }
  g_cap.stop = false;
  g_cap.worker = std::thread(CaptureThread, cfg);
}

// ------------------------------------------------------------------------------------------------
// Update check
// ------------------------------------------------------------------------------------------------
static std::thread g_updThread;
static std::mutex g_updMtx;
static std::string g_updLatest;  // newer tag, empty if none
static std::atomic<bool> g_updStarted{false};

static std::string HttpGetGithubLatest() {
  std::string body;
  HINTERNET s = WinHttpOpen(L"MiniMirror/" MM_VERSION_W, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
  if (!s) return body;
  WinHttpSetTimeouts(s, 5000, 5000, 5000, 5000);
  HINTERNET c = WinHttpConnect(s, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
  HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", L"/repos/jayschrutedev/MiniMirror/releases/latest", nullptr,
                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
  if (r) {
    WinHttpAddRequestHeaders(r, L"Accept: application/vnd.github+json", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
    if (WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
      DWORD code = 0, sz = sizeof(code);
      WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &code, &sz, nullptr);
      if (code == 200) {
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(r, &avail) && avail && body.size() < 200000) {
          std::string chunk(avail, '\0'); DWORD got = 0;
          if (!WinHttpReadData(r, &chunk[0], avail, &got) || !got) break;
          body.append(chunk.data(), got);
        }
      }
    }
    WinHttpCloseHandle(r);
  }
  if (c) WinHttpCloseHandle(c);
  WinHttpCloseHandle(s);
  return body;
}

struct Ver { int n[3] = {0, 0, 0}; std::string pre; };
static Ver ParseVer(std::string t) {
  Ver v; if (!t.empty() && (t[0] == 'v' || t[0] == 'V')) t.erase(0, 1);
  size_t dash = t.find('-'); if (dash != std::string::npos) { v.pre = t.substr(dash + 1); t = t.substr(0, dash); }
  sscanf_s(t.c_str(), "%d.%d.%d", &v.n[0], &v.n[1], &v.n[2]);
  return v;
}
static bool Newer(const Ver& a, const Ver& b) {  // a newer than b?
  for (int i = 0; i < 3; ++i) if (a.n[i] != b.n[i]) return a.n[i] > b.n[i];
  if (a.pre.empty() != b.pre.empty()) return a.pre.empty();  // release beats pre-release
  return a.pre > b.pre;
}

static void StartUpdateCheck() {
  if (g_updStarted.exchange(true)) return;
  g_updThread = std::thread([] {
    std::string body = HttpGetGithubLatest();
    size_t k = body.find("\"tag_name\"");
    if (k == std::string::npos) { LOGI("Update check: no answer"); return; }
    size_t q1 = body.find('"', body.find(':', k) + 1); size_t q2 = q1 == std::string::npos ? q1 : body.find('"', q1 + 1);
    if (q2 == std::string::npos) return;
    std::string tag = body.substr(q1 + 1, q2 - q1 - 1);
    if (Newer(ParseVer(tag), ParseVer(MM_VERSION))) {
      std::lock_guard<std::mutex> lk(g_updMtx); g_updLatest = tag;
      LOGI("Update available: %s", tag.c_str());
    } else {
      LOGI("Up to date (latest release %s)", tag.c_str());
    }
  });
}

// ------------------------------------------------------------------------------------------------
// Shader: crop, ultra wide (horizontal) and combining both eyes
// ------------------------------------------------------------------------------------------------
static const char* kEffect = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float4 crop;
uniform float strength;
uniform float combined;
uniform float overlap;
uniform float blend;
sampler_state def_sampler { Filter = Linear; AddressU = Clamp; AddressV = Clamp; };
struct VertInOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };
VertInOut VSDefault(VertInOut v) { VertInOut o; o.pos = mul(float4(v.pos.xyz, 1.0), ViewProj); o.uv = v.uv; return o; }
float4 PSWarp(VertInOut v) : TARGET {
  float2 uv = v.uv;
  float x = uv.x * 2.0 - 1.0;
  x = (1.0 - strength) * x + strength * x * x * x;
  uv.x = x * 0.5 + 0.5;
  uv = lerp(crop.xy, crop.zw, uv);
  if (combined < 0.5) return image.Sample(def_sampler, uv);
  float span = 2.0 - overlap;
  float X = uv.x * span;
  float c = 1.0 - overlap * 0.5;
  float hw = max(overlap * blend * 0.5, 0.0001);
  float w = smoothstep(c - hw, c + hw, X);
  float2 uvL = float2(saturate(X) * 0.5, uv.y);
  float2 uvR = float2(0.5 + saturate(X - (1.0 - overlap)) * 0.5, uv.y);
  return lerp(image.Sample(def_sampler, uvL), image.Sample(def_sampler, uvR), w);
}
technique Draw { pass { vertex_shader = VSDefault(v); pixel_shader = PSWarp(v); } }
)";

// ------------------------------------------------------------------------------------------------
// Source
// ------------------------------------------------------------------------------------------------
struct MiniMirror {
  obs_source_t* source = nullptr;
  CaptureCfg cfg;
  float cropL = 0, cropR = 0, cropT = 0, cropB = 0, wide = 0, overlap = 0.5f, blend = 0.1f;
  bool checkUpdates = true;
  bool shown = false;
  // render side
  gs_texture_t* tex = nullptr; gs_effect_t* effect = nullptr; uint64_t serial = ~0ull;
};

// Starting/stopping the capture can take a moment, so it runs on its own controller thread and
// never blocks OBS's UI or render thread.
static std::mutex g_ctrlMtx;
static std::condition_variable g_ctrlCv;
static bool g_ctrlWake = false, g_ctrlQuit = false;
static std::thread g_ctrl;

static void DoReconcile() {
  CaptureCfg want; bool need = false, running = false; CaptureCfg have;
  {
    std::lock_guard<std::mutex> lk(g_cap.mtx);
    need = !g_cap.active.empty();
    if (need) want = g_cap.active.front()->cfg;
    running = g_cap.running; have = g_cap.cfg;
  }
  if (!need && running) { StopCapture(); LOGI("Capture stopped (source not visible)"); }
  else if (need && !running) { StartCapture(want); LOGI("Capture started"); }
  else if (need && running && want != have) { StopCapture(); StartCapture(want); LOGI("Capture settings changed"); }
}

static void ControllerLoop() {
  std::unique_lock<std::mutex> lk(g_ctrlMtx);
  while (!g_ctrlQuit) {
    g_ctrlCv.wait(lk, [] { return g_ctrlWake || g_ctrlQuit; });
    if (g_ctrlQuit) break;
    g_ctrlWake = false;
    lk.unlock();
    DoReconcile();
    lk.lock();
  }
  lk.unlock();
  StopCapture();
}

static void ReconcileCapture() {
  { std::lock_guard<std::mutex> lk(g_ctrlMtx); g_ctrlWake = true; }
  g_ctrlCv.notify_one();
}

static void ReadSettings(MiniMirror* mm, obs_data_t* s) {
  CaptureCfg c;
  c.width = (int)obs_data_get_int(s, "width");
  c.height = (int)obs_data_get_int(s, "height");
  uint32_t o = 0;
  const char* eye = obs_data_get_string(s, "eye");
  if (strcmp(eye, "left") == 0) o |= kOptLeftEye;
  else if (strcmp(eye, "right") == 0) o |= kOptRightEye;
  c.combined = strcmp(eye, "combined") == 0;
  if (obs_data_get_bool(s, "postdistortion")) o |= kOptPostDistortion;
  if (obs_data_get_bool(s, "guardian")) o |= kOptGuardian;
  if (obs_data_get_bool(s, "notifications")) o |= kOptNotifications;
  if (obs_data_get_bool(s, "systemgui")) o |= kOptSystemGui;
  c.options = o;
  { std::lock_guard<std::mutex> lk(g_cap.mtx); mm->cfg = c; }
  mm->cropL = (float)obs_data_get_int(s, "crop_left") / 100.f;
  mm->cropR = (float)obs_data_get_int(s, "crop_right") / 100.f;
  mm->cropT = (float)obs_data_get_int(s, "crop_top") / 100.f;
  mm->cropB = (float)obs_data_get_int(s, "crop_bottom") / 100.f;
  mm->wide = std::min(0.9f, std::max(-0.45f, (float)obs_data_get_double(s, "fisheye")));
  mm->overlap = (float)obs_data_get_int(s, "overlap") / 100.f;
  mm->blend = (float)obs_data_get_int(s, "blend") / 100.f;
  mm->checkUpdates = obs_data_get_bool(s, "check_updates");
}

static const char* mm_get_name(void*) { return T("MiniMirror"); }

static void* mm_create(obs_data_t* settings, obs_source_t* source) {
  MiniMirror* mm = new MiniMirror();
  mm->source = source;
  ReadSettings(mm, settings);
  obs_enter_graphics();
  char* err = nullptr;
  mm->effect = gs_effect_create(kEffect, "mini_mirror_effect", &err);
  if (!mm->effect) LOGW("Shader error: %s", err ? err : "?");
  bfree(err);
  if (!g_obsLuidValid) {
    ID3D11Device* od = (ID3D11Device*)gs_get_device_obj();
    IDXGIDevice* dd = nullptr; IDXGIAdapter* a = nullptr;
    if (od && SUCCEEDED(od->QueryInterface(IID_PPV_ARGS(&dd))) && SUCCEEDED(dd->GetAdapter(&a))) {
      DXGI_ADAPTER_DESC d; a->GetDesc(&d); g_obsLuid = d.AdapterLuid; g_obsLuidValid = true;
    }
    if (a) a->Release();
    if (dd) dd->Release();
  }
  obs_leave_graphics();
  if (mm->checkUpdates) StartUpdateCheck();
  return mm;
}

static void mm_show(void* data) {
  MiniMirror* mm = (MiniMirror*)data;
  {
    std::lock_guard<std::mutex> lk(g_cap.mtx);
    if (mm->shown) return;
    mm->shown = true;
    g_cap.active.push_back(mm);
  }
  ReconcileCapture();
}

static void mm_hide(void* data) {
  MiniMirror* mm = (MiniMirror*)data;
  {
    std::lock_guard<std::mutex> lk(g_cap.mtx);
    if (!mm->shown) return;
    mm->shown = false;
    g_cap.active.erase(std::remove(g_cap.active.begin(), g_cap.active.end(), mm), g_cap.active.end());
  }
  ReconcileCapture();
}

static void mm_destroy(void* data) {
  MiniMirror* mm = (MiniMirror*)data;
  mm_hide(mm);
  obs_enter_graphics();
  if (mm->tex) gs_texture_destroy(mm->tex);
  if (mm->effect) gs_effect_destroy(mm->effect);
  obs_leave_graphics();
  delete mm;
}

static void mm_update(void* data, obs_data_t* settings) {
  MiniMirror* mm = (MiniMirror*)data;
  ReadSettings(mm, settings);
  ReconcileCapture();
}

static void mm_defaults(obs_data_t* s) {
  obs_data_set_default_int(s, "width", 1280);
  obs_data_set_default_int(s, "height", 720);
  obs_data_set_default_string(s, "eye", "right");
  obs_data_set_default_bool(s, "postdistortion", false);
  obs_data_set_default_bool(s, "guardian", false);
  obs_data_set_default_bool(s, "notifications", false);
  obs_data_set_default_bool(s, "systemgui", true);
  obs_data_set_default_int(s, "crop_left", 0);
  obs_data_set_default_int(s, "crop_right", 0);
  obs_data_set_default_int(s, "crop_top", 0);
  obs_data_set_default_int(s, "crop_bottom", 0);
  obs_data_set_default_double(s, "fisheye", 0.0);
  obs_data_set_default_int(s, "overlap", 50);
  obs_data_set_default_int(s, "blend", 10);
  obs_data_set_default_bool(s, "check_updates", true);
}

static std::string StatusText(MiniMirror* mm) {
  Status st; bool running; bool owner; CaptureCfg capCfg; uint64_t frames;
  {
    std::lock_guard<std::mutex> lk(g_cap.mtx);
    st = g_cap.status; running = g_cap.running; capCfg = g_cap.cfg;
    owner = !g_cap.active.empty() && g_cap.active.front() == mm;
  }
  frames = g_cap.frames;
  std::string s;
  if (!running) s = T("Status.Idle");
  else switch (st) {
    case Status::NoRuntime: s = T("Status.NoRuntime"); break;
    case Status::WaitingLink: s = T("Status.WaitingLink"); break;
    case Status::Incompatible: s = T("Status.Incompatible"); break;
    case Status::WaitingFrame: s = T("Status.WaitingFrame"); break;
    case Status::GpuMismatch: s = T("Status.GpuMismatch"); break;
    case Status::Error: s = T("Status.Error"); break;
    case Status::Running: s = T("Status.Running"); break;
    case Status::Black: s = T("Status.Black"); break;
    default: s = T("Status.Idle"); break;
  }
  if (running && !owner && capCfg != mm->cfg) { s += "\n"; s += T("Status.OtherOwner"); }
  (void)frames;
  return s;
}

static std::string Diagnostics() {
  std::string d;
  char b[512];
  std::lock_guard<std::mutex> lk(g_cap.mtx);
  snprintf(b, sizeof(b), "Mini Mirror %s | OBS %s\nMeta Link runtime: %s\n", MM_VERSION, obs_get_version_string(),
           g_cap.runtimeVersion.empty() ? "-" : g_cap.runtimeVersion.c_str());
  d += b;
  snprintf(b, sizeof(b), "Status: %d | running: %d | visible sources: %d | frames: %llu\n", (int)g_cap.status, (int)g_cap.running,
           (int)g_cap.active.size(), (unsigned long long)g_cap.frames.load());
  d += b;
  snprintf(b, sizeof(b), "Capture: %dx%d options 0x%X combined %d | texture %dx%d\n", g_cap.cfg.width, g_cap.cfg.height,
           g_cap.cfg.options, (int)g_cap.cfg.combined, g_cap.texW, g_cap.texH);
  d += b;
  if (!g_cap.lastError.empty()) { d += "Last error: " + g_cap.lastError + "\n"; }
  d += "Recent events:\n";
  std::lock_guard<std::mutex> lk2(g_evMtx);
  for (auto& e : g_events) { d += "  " + e + "\n"; }
  return d;
}

static void CopyToClipboard(const std::string& utf8) {
  int n = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
  HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, n * sizeof(wchar_t));
  if (!h) return;
  MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, (wchar_t*)GlobalLock(h), n);
  GlobalUnlock(h);
  if (OpenClipboard(nullptr)) { EmptyClipboard(); SetClipboardData(CF_UNICODETEXT, h); CloseClipboard(); }
  else GlobalFree(h);
}

static bool DiagClicked(obs_properties_t*, obs_property_t*, void*) {
  CopyToClipboard(Diagnostics());
  LOGI("Diagnostics copied to clipboard");
  return true;
}
static bool RefreshClicked(obs_properties_t* props, obs_property_t*, void* data) {
  MiniMirror* mm = (MiniMirror*)data;
  if (!mm) return false;
  obs_property_t* t = obs_properties_get(props, "status_text");
  if (t) obs_property_set_description(t, StatusText(mm).c_str());
  return true;
}

// "Fit to screen" / "Stretch to screen" for every scene item of this source (like OBS Ctrl+F / Ctrl+S).
// Uses a bounding box, so later crop changes keep the image filling the screen.
struct FitCtx { obs_source_t* source; enum obs_bounds_type type; int count; };

static bool FitItem(obs_scene_t*, obs_sceneitem_t* item, void* param) {
  FitCtx* c = (FitCtx*)param;
  if (obs_sceneitem_get_source(item) != c->source) return true;
  struct obs_video_info ovi;
  if (!obs_get_video_info(&ovi)) return true;
  struct obs_transform_info info = {};
  obs_sceneitem_get_info2(item, &info);
  vec2_set(&info.pos, 0.f, 0.f);
  vec2_set(&info.scale, 1.f, 1.f);
  info.rot = 0.f;
  info.alignment = OBS_ALIGN_LEFT | OBS_ALIGN_TOP;
  info.bounds_type = c->type;
  info.bounds_alignment = OBS_ALIGN_CENTER;
  vec2_set(&info.bounds, (float)ovi.base_width, (float)ovi.base_height);
  obs_sceneitem_set_info2(item, &info);
  c->count++;
  return true;
}

static bool FitScene(void* param, obs_source_t* sceneSource) {
  if (obs_source_is_group(sceneSource)) return true;  // items inside groups use group coordinates
  obs_scene_t* scene = obs_scene_from_source(sceneSource);
  if (scene) obs_scene_enum_items(scene, FitItem, param);
  return true;
}

static void FitAll(MiniMirror* mm, enum obs_bounds_type type) {
  if (!mm) return;
  FitCtx c = {mm->source, type, 0};
  obs_enum_scenes(FitScene, &c);
  LOGI("%s applied to %d scene item(s)", type == OBS_BOUNDS_STRETCH ? "Stretch to screen" : "Fit to screen", c.count);
}
static bool FitClicked(obs_properties_t*, obs_property_t*, void* data) { FitAll((MiniMirror*)data, OBS_BOUNDS_SCALE_INNER); return false; }
static bool StretchClicked(obs_properties_t*, obs_property_t*, void* data) { FitAll((MiniMirror*)data, OBS_BOUNDS_STRETCH); return false; }

static bool ReconnectClicked(obs_properties_t* props, obs_property_t*, void* data) {
  g_cap.reconnect = true;
  LOGI("Reconnect button pressed");
  return RefreshClicked(props, nullptr, data);
}

static bool EyeModified(obs_properties_t* props, obs_property_t*, obs_data_t* s) {
  bool c = strcmp(obs_data_get_string(s, "eye"), "combined") == 0;
  obs_property_set_enabled(obs_properties_get(props, "overlap"), c);
  obs_property_set_enabled(obs_properties_get(props, "blend"), c);
  return true;
}

static obs_properties_t* mm_properties(void* data) {
  MiniMirror* mm = (MiniMirror*)data;
  obs_properties_t* p = obs_properties_create();
  obs_property_t* q;

  // Capture
  obs_properties_t* g1 = obs_properties_create();
  obs_properties_add_int(g1, "width", T("Width"), 320, 3840, 16);
  obs_properties_add_int(g1, "height", T("Height"), 180, 2160, 16);
  obs_property_t* eye = obs_properties_add_list(g1, "eye", T("Eye"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
  obs_property_list_add_string(eye, T("Eye.Right"), "right");
  obs_property_list_add_string(eye, T("Eye.Left"), "left");
  obs_property_list_add_string(eye, T("Eye.Both"), "both");
  obs_property_list_add_string(eye, T("Eye.Combined"), "combined");
  obs_property_set_modified_callback(eye, EyeModified);
  obs_properties_add_bool(g1, "postdistortion", T("PostDistortion"));
  obs_properties_add_bool(g1, "guardian", T("ShowGuardian"));
  obs_properties_add_bool(g1, "notifications", T("ShowNotifications"));
  obs_properties_add_bool(g1, "systemgui", T("ShowSystemMenus"));
  obs_properties_add_group(p, "grp_capture", T("Group.Capture"), OBS_GROUP_NORMAL, g1);

  // Crop
  obs_properties_t* g2 = obs_properties_create();
  q = obs_properties_add_int_slider(g2, "crop_left", T("Crop.Left"), 0, 45, 1); obs_property_int_set_suffix(q, " %");
  q = obs_properties_add_int_slider(g2, "crop_right", T("Crop.Right"), 0, 45, 1); obs_property_int_set_suffix(q, " %");
  q = obs_properties_add_int_slider(g2, "crop_top", T("Crop.Top"), 0, 45, 1); obs_property_int_set_suffix(q, " %");
  q = obs_properties_add_int_slider(g2, "crop_bottom", T("Crop.Bottom"), 0, 45, 1); obs_property_int_set_suffix(q, " %");
  obs_properties_add_button(g2, "fit_screen", T("FitScreen"), FitClicked);
  obs_properties_add_button(g2, "stretch_screen", T("StretchScreen"), StretchClicked);
  obs_properties_add_group(p, "grp_crop", T("Group.Crop"), OBS_GROUP_NORMAL, g2);

  // Shape
  obs_properties_t* g3 = obs_properties_create();
  obs_properties_add_float_slider(g3, "fisheye", T("UltraWide"), -0.45, 0.9, 0.01);
  q = obs_properties_add_int_slider(g3, "overlap", T("Overlap"), 5, 95, 1); obs_property_int_set_suffix(q, " %");
  q = obs_properties_add_int_slider(g3, "blend", T("Blend"), 5, 100, 1); obs_property_int_set_suffix(q, " %");
  obs_properties_add_group(p, "grp_shape", T("Group.Shape"), OBS_GROUP_NORMAL, g3);

  // Status
  obs_properties_t* g0 = obs_properties_create();
  std::string st = mm ? StatusText(mm) : std::string(T("Status.Idle"));
  q = obs_properties_add_text(g0, "status_text", st.c_str(), OBS_TEXT_INFO);
  std::string upd;
  { std::lock_guard<std::mutex> lk(g_updMtx); upd = g_updLatest; }
  if (!upd.empty()) {
    char b[256]; snprintf(b, sizeof(b), T("Update.Available"), upd.c_str());
    q = obs_properties_add_text(g0, "update_text", b, OBS_TEXT_INFO);
    obs_property_text_set_info_type(q, OBS_TEXT_INFO_WARNING);
    q = obs_properties_add_button(g0, "open_download", T("Update.Open"), nullptr);
    obs_property_button_set_type(q, OBS_BUTTON_URL);
    obs_property_button_set_url(q, (char*)kRepoReleases);
  }
  obs_properties_add_button(g0, "refresh", T("Refresh"), RefreshClicked);
  obs_properties_add_button(g0, "reconnect", T("Reconnect"), ReconnectClicked);
  obs_properties_add_button(g0, "diagnostics", T("CopyDiagnostics"), DiagClicked);
  obs_properties_add_bool(g0, "check_updates", T("CheckUpdates"));
  std::string ver = MM_VERSION;
  size_t dash = ver.find('-');
  if (dash != std::string::npos) ver.erase(dash);  // "0.9.0-beta" -> "0.9.0"
  ver = "Mini Mirror " + ver;
  obs_properties_add_group(p, "grp_status", ver.c_str(), OBS_GROUP_NORMAL, g0);

  return p;
}

static void CurrentTex(MiniMirror* mm, int& tw, int& th, bool& combined) {
  std::lock_guard<std::mutex> lk(g_cap.mtx);
  tw = g_cap.texW; th = g_cap.texH; combined = g_cap.texW ? g_cap.texCfg.combined : mm->cfg.combined;
}

static uint32_t BaseW(MiniMirror* mm) {
  int tw, th; bool comb; CurrentTex(mm, tw, th, comb);
  if (comb) {
    float eyeW = tw ? tw * 0.5f : (float)mm->cfg.width;
    return (uint32_t)(eyeW * (2.f - mm->overlap) + 0.5f);
  }
  return tw ? (uint32_t)tw : (uint32_t)mm->cfg.width;
}
static uint32_t BaseH(MiniMirror* mm) {
  int tw, th; bool comb; CurrentTex(mm, tw, th, comb);
  return th ? (uint32_t)th : (uint32_t)mm->cfg.height;
}
static uint32_t mm_width(void* data) {
  MiniMirror* mm = (MiniMirror*)data;
  float f = std::max(0.1f, 1.f - mm->cropL - mm->cropR);
  return (uint32_t)(BaseW(mm) * f + 0.5f);
}
static uint32_t mm_height(void* data) {
  MiniMirror* mm = (MiniMirror*)data;
  float f = std::max(0.1f, 1.f - mm->cropT - mm->cropB);
  return (uint32_t)(BaseH(mm) * f + 0.5f);
}

static void mm_render(void* data, gs_effect_t*) {
  MiniMirror* mm = (MiniMirror*)data;
  HANDLE h = nullptr; bool changed = false; bool combined = false; int tw = 0;
  {
    std::lock_guard<std::mutex> lk(g_cap.mtx);
    if (mm->serial != g_cap.serial) { mm->serial = g_cap.serial; h = g_cap.shared; changed = true; }
    combined = g_cap.texCfg.combined; tw = g_cap.texW;
  }
  if (changed) {
    if (mm->tex) { gs_texture_destroy(mm->tex); mm->tex = nullptr; }
    if (h) {
      mm->tex = gs_texture_open_shared((uint32_t)(uintptr_t)h);
      if (!mm->tex) { SetStatus(Status::GpuMismatch); LOGW("OBS could not open the shared image"); }
    }
  }
  if (!mm->tex || !mm->effect || !tw) return;
  uint32_t w = mm_width(mm), hgt = mm_height(mm);
  struct vec4 crop;
  vec4_set(&crop, mm->cropL, mm->cropT, 1.f - mm->cropR, 1.f - mm->cropB);
  gs_effect_set_texture(gs_effect_get_param_by_name(mm->effect, "image"), mm->tex);
  gs_effect_set_vec4(gs_effect_get_param_by_name(mm->effect, "crop"), &crop);
  gs_effect_set_float(gs_effect_get_param_by_name(mm->effect, "strength"), mm->wide);
  gs_effect_set_float(gs_effect_get_param_by_name(mm->effect, "combined"), combined ? 1.f : 0.f);
  gs_effect_set_float(gs_effect_get_param_by_name(mm->effect, "overlap"), mm->overlap);
  gs_effect_set_float(gs_effect_get_param_by_name(mm->effect, "blend"), mm->blend);
  while (gs_effect_loop(mm->effect, "Draw")) gs_draw_sprite(mm->tex, 0, w, hgt);
}

static struct obs_source_info g_info = {};

MODULE_EXPORT const char* obs_module_name(void) { return "Mini Mirror"; }
MODULE_EXPORT const char* obs_module_description(void) { return T("Description"); }

bool obs_module_load(void) {
  g_info.id = "mini_mirror_source";
  g_info.type = OBS_SOURCE_TYPE_INPUT;
  g_info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
  g_info.get_name = mm_get_name;
  g_info.create = mm_create;
  g_info.destroy = mm_destroy;
  g_info.update = mm_update;
  g_info.show = mm_show;
  g_info.hide = mm_hide;
  g_info.get_defaults = mm_defaults;
  g_info.get_properties = mm_properties;
  g_info.get_width = mm_width;
  g_info.get_height = mm_height;
  g_info.video_render = mm_render;
  g_info.icon_type = OBS_ICON_TYPE_GAME_CAPTURE;
  obs_register_source(&g_info);
  g_ctrl = std::thread(ControllerLoop);
  LOGI("version %s loaded", MM_VERSION);
  return true;
}

void obs_module_unload(void) {
  { std::lock_guard<std::mutex> lk(g_ctrlMtx); g_ctrlQuit = true; }
  g_ctrlCv.notify_one();
  if (g_ctrl.joinable()) g_ctrl.join();
  if (g_updThread.joinable()) g_updThread.join();
}
