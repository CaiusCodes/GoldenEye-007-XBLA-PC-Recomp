// ge - ReXGlue Recompiled Project
//
// Native renderer shader translation on the player's PC. See ge_native_shaders.h.

#include "ge_native_shaders.h"
#include "ge_shader_file.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>  // IStream and friends, left out by WIN32_LEAN_AND_MEAN, for dxcapi.h
#else
#include <dlfcn.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <dxcapi.h>  // outside Windows it brings DXC's own WinAdapter.h (COM types)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cwctype>
#include <filesystem>
#include <deque>
#include <memory>
#include <mutex>
#include <regex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <rex/cvar.h>
#include <rex/logging/api.h>
#include <rex/logging/macros.h>

#include "ge_paths.h"

#include "pch.h"  // XenosRecomp's common header (its sources build with it precompiled)
#include "shader_recompiler.h"

REXCVAR_DEFINE_BOOL(gpu_native_translate, true, "GPU",
                    "Native renderer: translate the game's shaders on this PC when they are first created "
                    "(cached in native_shaders)");

REXCVAR_DEFINE_BOOL(gpu_native_keep_hlsl, false, "GPU",
                    "Native renderer test: also save each translated shader's HLSL in the shader cache");

namespace ge::native_shaders {
namespace {

// Bumped whenever a translated shader changes: XenosRecomp fixes or patch_hlsl.
// 2: bool-conditioned exec blocks (cexec bN) honour their condition.
// 3: pixel shader inputs interpolated at the centroid under MSAA (centroid_inputs).
// 4: depth kept the other way round, worked out from w (precise_depth).
constexpr int kTranslationVersion = 4;

// XenosRecomp's shared definitions, prepended to every translated shader.
constexpr char kShaderCommon[] =
#include "ge_shader_common.inc"
    ;

// Containers known to send XenosRecomp into a runaway loop (52 GB in an
// earlier run): recorded as failed without translating.
constexpr uint64_t kSkip[] = {0x0C3F44DB1C250822ull};

// Paths are kept as on Windows (wide, '\' separators); outside Windows they
// reach the system with '/'.
#if defined(_WIN32)
std::wstring exe_folder() {
  wchar_t path[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring s(path, path + n);
  const size_t slash = s.find_last_of(L"\\/");
  return slash == std::wstring::npos ? L"." : s.substr(0, slash);
}
FILE* open_file(const std::wstring& path, const wchar_t* mode) { return _wfopen(path.c_str(), mode); }
bool move_file(const std::wstring& from, const std::wstring& to) {
  return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
void delete_file(const std::wstring& path) { DeleteFileW(path.c_str()); }
void make_dir(const std::wstring& path) { CreateDirectoryW(path.c_str(), nullptr); }
bool file_exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }
void lower_priority() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
#else
std::filesystem::path host_path(std::wstring path) {
  for (wchar_t& c : path)
    if (c == L'\\') c = L'/';
  return std::filesystem::path(path);
}
std::wstring exe_folder() {
  std::error_code ec;
  const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
  return ec ? std::wstring(L".") : exe.parent_path().wstring();
}
FILE* open_file(const std::wstring& path, const wchar_t* mode) {
  std::string m;
  for (const wchar_t* c = mode; *c; ++c) m += char(*c);
  return std::fopen(host_path(path).c_str(), m.c_str());
}
bool move_file(const std::wstring& from, const std::wstring& to) {
  std::error_code ec;
  std::filesystem::rename(host_path(from), host_path(to), ec);
  return !ec;
}
void delete_file(const std::wstring& path) {
  std::error_code ec;
  std::filesystem::remove(host_path(path), ec);
}
void make_dir(const std::wstring& path) {
  std::error_code ec;
  std::filesystem::create_directory(host_path(path), ec);
}
bool file_exists(const std::wstring& path) {
  std::error_code ec;
  return std::filesystem::exists(host_path(path), ec);
}
void lower_priority() {
#if defined(__APPLE__)
  // macOS has no gettid() and no per-thread nice; leave the thread as-is.
#else
  setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), 5);  // a per-thread nice on Linux
#endif
}
#endif

std::atomic<bool> g_spirv{false};

std::wstring file_name(uint64_t hash, bool vertex, const wchar_t* ext) {
  wchar_t name[64];
  swprintf(name, 64, L"\\%016llX.%ls.%ls", static_cast<unsigned long long>(hash), vertex ? L"vs" : L"ps", ext);
  return CacheDir() + name;
}

bool write_file(const std::wstring& path, const void* data, size_t size) {
  // Written under a temporary name and renamed, so a cut-off write never
  // leaves a broken shader in the cache.
  const std::wstring tmp = path + L".tmp";
  FILE* f = open_file(tmp, L"wb");
  if (!f) return false;
  const bool ok = std::fwrite(data, 1, size, f) == size;
  std::fclose(f);
  if (!ok || !move_file(tmp, path)) {
    delete_file(tmp);
    return false;
  }
  return true;
}

void replace_once(std::string& s, const std::string& from, const std::string& to) {
  const size_t at = s.find(from);
  if (at != std::string::npos) s.replace(at, from.size(), to);
}

// Pixel shader inputs interpolated at the centroid, as GoldenEye sets the
// Xenos up (the classic renderer reads SQ_CONTEXT_MISC / SQ_INTERPOLATOR_CNTL
// and gets centroids). At the pixel centre, a pixel only partly covered by a
// thin triangle extrapolated its texture coordinates past the triangle's edge:
// with MSAA the PP7 slide's highlight band came out as a bright dotted line,
// and thin edges sparkled elsewhere (issue #17). Without MSAA, centroid =
// centre.
void centroid_inputs(std::string& text) {
  if (text.find("in float4 iPos : SV_Position") == std::string::npos) return;  // vertex shader
  for (const std::string from : {"\tin float4 iTexCoord", "\tin float4 iColor"}) {
    const std::string to = "\tin centroid float4 " + from.substr(from.rfind(' ') + 1);
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
      text.replace(at, from.size(), to);
  }
}

// Depth the other way round (1 near, 0 far; g_reversed_z in ge_native_gpu.cpp).
// c19 = on, near / (far - near), near * far / (far - near), tolerance. A vertex
// on the game's projection gets its depth straight from w, which keeps the
// digits 1 - near / w loses far away; anything else (menus, other projections,
// a deliberate depth offset) keeps its own depth, turned round.
void precise_depth(std::string& text) {
  const std::string pos = "oPos.xy = oPos.xy * g_NativePosScale + g_NativePosOffset * oPos.w;";
  for (size_t at = text.find(pos); at != std::string::npos; at = text.find(pos, at + pos.size()))
    text.insert(at + pos.size(),
                " if (g_NativeDepth.x != 0.0) { precise const float ge_off = (oPos.w - oPos.z) + (g_NativeDepth.y * oPos.w - "
                "g_NativeDepth.z); oPos.z = abs(ge_off) <= g_NativeDepth.w * abs(oPos.w) ? g_NativeDepth.z - "
                "g_NativeDepth.y * oPos.w : oPos.w - oPos.z; }");
  // Pixel shaders that write depth themselves: turned round at every exit.
  const std::string out = "out float oDepth : SV_Depth";
  if (text.find(out) == std::string::npos) return;
  replace_once(text, out, "out float ge_depth : SV_Depth");
  text.insert(0, "static float oDepth = 0.0;\n");  // (main carries attributes on Direct3D 12: nothing fits right before it)
  const std::string leave = "ge_depth = g_NativeDepth.x != 0.0 ? 1.0 - oDepth : oDepth; ";
  for (size_t at = text.find("return;"); at != std::string::npos; at = text.find("return;", at + leave.size() + 7))
    text.insert(at, "{ " + leave), text.insert(at + leave.size() + 9, " }");
  text.insert(text.rfind('}'), "\t" + leave + "\n");
}

// The HLSL the renderer needs, as native/translate_shaders.ps1 makes it: the
// spec constants and position scale/offset come from the shared constants
// (c17.y, c18), alpha test is always compiled in (threshold 0 = off).
std::string patch_hlsl(std::string text, bool spirv) {
  centroid_inputs(text);
  if (spirv) {
    // XenosRecomp's Vulkan side: constants through buffer addresses in push
    // constants. The same shared fields (c17.y, c18) as below, and the spec
    // constants from there instead of a pipeline specialisation constant.
    replace_once(text, "[[vk::constant_id(0)]] const uint g_SpecConstants = 0;\n\n#define g_SpecConstants() g_SpecConstants",
                 "#define g_NativeSpecConstants vk::RawBufferLoad<uint>(g_PushConstants.SharedConstants + 276)\n"
                 "#define g_NativePosScale vk::RawBufferLoad<float2>(g_PushConstants.SharedConstants + 288)\n"
                 "#define g_NativePosOffset vk::RawBufferLoad<float2>(g_PushConstants.SharedConstants + 296)\n"
                 "#define g_NativeDepth vk::RawBufferLoad<float4>(g_PushConstants.SharedConstants + 304)\n"
                 "#define g_SpecConstants() g_NativeSpecConstants");
    replace_once(text, "oPos.xy += g_HalfPixelOffset * oPos.w;",
                 "oPos.xy = oPos.xy * g_NativePosScale + g_NativePosOffset * oPos.w;");
    precise_depth(text);
    return text;
  }
  replace_once(text, "float g_AlphaThreshold : packoffset(c17.x);",
               "float g_AlphaThreshold : packoffset(c17.x); \\\n    uint g_NativeSpecConstants : packoffset(c17.y); \\\n"
               "    float2 g_NativePosScale : packoffset(c18.x); \\\n    float2 g_NativePosOffset : packoffset(c18.z); \\\n    float4 g_NativeDepth : packoffset(c19.x);");
  replace_once(text, "oPos.xy += g_HalfPixelOffset * oPos.w;",
               "oPos.xy = oPos.xy * g_NativePosScale + g_NativePosOffset * oPos.w;");
  precise_depth(text);
  return text + "\nuint g_SpecConstants() { return g_NativeSpecConstants; }\n";
}

// Bytes of its constant buffer a shader reads: the highest register its
// VertexShaderConstants / PixelShaderConstants cbuffer declares (as
// native/cb_sizes.py).
uint32_t cb_bytes(const std::string& text, bool vertex) {
  const std::string name = vertex ? "cbuffer VertexShaderConstants" : "cbuffer PixelShaderConstants";
  const size_t at = text.find(name);
  if (at == std::string::npos) return 0;
  const size_t open = text.find('{', at), close = text.find('}', at);
  if (open == std::string::npos || close == std::string::npos || close < open) return 0;
  static const std::regex decl(R"(^\s*\w+\s+\w+(?:\[(\d+)\])?\s*:\s*packoffset\(c(\d+))");
  uint32_t top = 0;
  size_t line = open + 1;
  while (line < close) {
    size_t end = text.find('\n', line);
    if (end == std::string::npos || end > close) end = close;
    std::smatch m;
    const std::string l = text.substr(line, end - line);
    if (std::regex_search(l, m, decl))
      top = std::max<uint32_t>(top, uint32_t(std::stoul(m[2].str()) + (m[1].matched ? std::stoul(m[1].str()) : 1)));
    line = end + 1;
  }
  return top * 16;
}

struct Dxc {
  IDxcCompiler3* compiler = nullptr;
  IDxcUtils* utils = nullptr;
  // dxcompiler.dll (and the dxil.dll it signs with) is loaded only here, when a
  // shader is translated: the exe must still start without it (Xenos mode).
  // Elsewhere libdxcompiler.so beside the game (SPIR-V needs no dxil).
  Dxc() {
    static const auto create = [] {
#if defined(_WIN32)
      HMODULE dll = LoadLibraryW(L"dxcompiler.dll");
      return dll ? reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(dll, "DxcCreateInstance")) : nullptr;
#else
      const std::string path = host_path(exe_folder() + L"/libdxcompiler.so").string();
      void* so = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
      if (!so) so = dlopen("libdxcompiler.so", RTLD_NOW | RTLD_LOCAL);
      return so ? reinterpret_cast<DxcCreateInstanceProc>(dlsym(so, "DxcCreateInstance")) : nullptr;
#endif
    }();
    if (!create) return;
    create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler));
    create(CLSID_DxcUtils, IID_PPV_ARGS(&utils));
  }
  ~Dxc() {
    if (compiler) compiler->Release();
    if (utils) utils->Release();
  }
  bool compile(const std::string& source, bool vertex, bool spirv, std::vector<uint8_t>& dxil, std::string& errors) {
    return compile(source, vertex ? L"vs_6_0" : L"ps_6_0", dxil, errors, spirv, vertex);
  }
  // SPIR-V as XenosRecomp builds it (DX buffer layout; vertex shaders flip Y
  // into Vulkan's clip space).
  bool compile(const std::string& source, const wchar_t* profile, std::vector<uint8_t>& dxil, std::string& errors,
               bool spirv = false, bool vertex = false) {
    if (!compiler) {
      errors = "the shader compiler (dxcompiler) could not be loaded";
      return false;
    }
    DxcBuffer buffer{source.data(), source.size(), DXC_CP_UTF8};
    std::vector<const wchar_t*> args = {L"-T", profile, L"-HV", L"2021", L"-all-resources-bound",
                                        L"-Wno-ignored-attributes", L"-Qstrip_debug"};
    if (spirv) {
      args.insert(args.end(), {L"-spirv", L"-fvk-use-dx-layout", L"-fspv-target-env=vulkan1.2"});
      if (vertex) args.push_back(L"-fvk-invert-y");
    } else {
      args.push_back(L"-Qstrip_reflect");
    }
    IDxcResult* result = nullptr;
    if (FAILED(compiler->Compile(&buffer, args.data(), UINT32(args.size()), nullptr, IID_PPV_ARGS(&result))) || !result) {
      errors = "DXC Compile failed";
      return false;
    }
    HRESULT status = E_FAIL;
    result->GetStatus(&status);
    IDxcBlobUtf8* messages = nullptr;
    if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&messages), nullptr)) && messages) {
      if (messages->GetStringLength()) errors.assign(messages->GetStringPointer(), messages->GetStringLength());
      messages->Release();
    }
    IDxcBlob* object = nullptr;
    if (SUCCEEDED(status) && SUCCEEDED(result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&object), nullptr)) && object) {
      const auto* p = static_cast<const uint8_t*>(object->GetBufferPointer());
      dxil.assign(p, p + object->GetBufferSize());
      object->Release();
    }
    result->Release();
    return SUCCEEDED(status) && !dxil.empty();
  }
};

struct Job {
  uint64_t hash = 0;
  bool spirv = false;  // the output the renderer asked for (jobs are keyed by hash and this)
  std::vector<uint8_t> container;
  bool done = false, ok = false;
};

struct Pool {
  std::mutex mutex;
  std::condition_variable work, finished;
  std::deque<std::shared_ptr<Job>> queue;
  std::unordered_map<uint64_t, std::shared_ptr<Job>> jobs;  // queued, running or done
  std::unordered_set<uint64_t> damaged;                     // cached files that can't be used: translated again
  bool started = false;

  void start() {
    if (started) return;
    started = true;
    // Leave the game thread and one more core alone.
    const unsigned n = std::max(1u, std::min(6u, std::thread::hardware_concurrency() > 2
                                                     ? std::thread::hardware_concurrency() - 2
                                                     : 1u));
    for (unsigned i = 0; i < n; ++i) std::thread([this] { run(); }).detach();
  }

  void run() {
    lower_priority();
    Dxc dxc;
    for (;;) {
      std::shared_ptr<Job> job;
      {
        std::unique_lock lock(mutex);
        work.wait(lock, [this] { return !queue.empty(); });
        job = std::move(queue.front());
        queue.pop_front();
      }
      const bool ok = translate(*job, dxc);
      {
        std::lock_guard lock(mutex);
        job->ok = ok;
        job->done = true;
        job->container.clear();
        job->container.shrink_to_fit();
      }
      finished.notify_all();
    }
  }

  static bool translate(const Job& job, Dxc& dxc) {
    const auto& c = job.container;
    if (c.size() < 36 || std::find(std::begin(kSkip), std::end(kSkip), job.hash) != std::end(kSkip)) return false;
    const bool vertex = (c[3] & 1) != 0;  // container flags 0x102A11xx: bit 0 = vertex shader
    const auto t0 = std::chrono::steady_clock::now();
    std::string hlsl;
    try {
      ShaderRecompiler recompiler;
      recompiler.recompile(c.data(), std::string_view(kShaderCommon, sizeof(kShaderCommon) - 1));
      hlsl = patch_hlsl(std::move(recompiler.out), job.spirv);
    } catch (...) {
      REXKRNL_WARN("GENATIVE shader {:016X}: translation failed", job.hash);
      return false;
    }
    if (REXCVAR_GET(gpu_native_keep_hlsl)) write_file(file_name(job.hash, vertex, L"hlsl"), hlsl.data(), hlsl.size());
    std::vector<uint8_t> dxil;
    std::string errors;
    if (!dxc.compile(hlsl, vertex, job.spirv, dxil, errors)) {
      REXKRNL_WARN("GENATIVE shader {:016X}: compile failed: {}", job.hash, errors.substr(0, 400));
      return false;
    }
    const uint32_t reads = cb_bytes(hlsl, vertex);
    const std::string cb = std::to_string(reads), check = shader_file::CheckLine(dxil, reads);
    if (!write_file(file_name(job.hash, vertex, L"cbsize"), cb.data(), cb.size()) ||
        !write_file(file_name(job.hash, vertex, job.spirv ? L"check.spv" : L"check.dxil"), check.data(), check.size()) ||
        !write_file(file_name(job.hash, vertex, job.spirv ? L"final.spv" : L"final.dxil"), dxil.data(), dxil.size()))
      return false;
    REXKRNL_INFO("GENATIVE shader {:016X} ({}) translated in {:.0f} ms", job.hash, vertex ? "vs" : "ps",
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    return true;
  }
};

Pool& pool() {
  static Pool* p = new Pool;  // never destroyed: its threads run for the life of the process
  return *p;
}

}  // namespace

const std::wstring& CacheDir() {
  static const std::wstring dir = [] {
    std::wstring exe = exe_folder();
    const size_t slash = exe.find_last_of(L"\\/");
    std::wstring leaf = slash == std::wstring::npos ? exe : exe.substr(slash + 1);
    for (wchar_t& ch : leaf) ch = wchar_t(towlower(ch));
    // Release: in the saves folder (resources\userdata, or the folder chosen in setup).
    const std::wstring user_data = ge::UserDataRoot().wstring();
    std::wstring d = leaf == L"runtime" ? user_data + L"\\native_shaders" : exe + L"\\native_shaders";
    if (leaf == L"runtime") make_dir(user_data);
    make_dir(d);
    // One folder per translation version: shaders from an older translator or
    // patch_hlsl are never picked up.
    d += L"\\v" + std::to_wstring(kTranslationVersion);
    make_dir(d);
    return d;
  }();
  return dir;
}

void Request(uint64_t hash, std::vector<uint8_t> container) {
  if (!REXCVAR_GET(gpu_native_translate) || container.size() < 36) return;
  const bool vertex = (container[3] & 1) != 0;
  Pool& p = pool();
  {
    std::lock_guard lock(p.mutex);
    const uint64_t key = hash ^ (g_spirv.load() ? 0x5350495256ull : 0);
    if (p.jobs.count(key)) return;
    if (!p.damaged.count(key) && file_exists(file_name(hash, vertex, FinalExtension()))) return;
    auto job = std::make_shared<Job>();
    job->hash = hash;
    job->spirv = g_spirv.load();
    job->container = std::move(container);
    p.jobs[key] = job;
    p.queue.push_back(std::move(job));
    p.start();
  }
  p.work.notify_one();
}

bool ReadCached(uint64_t hash, bool vertex, std::vector<uint8_t>& code, uint32_t& cb_bytes) {
  auto read = [](const std::wstring& path, std::vector<uint8_t>& out) {
    FILE* f = open_file(path, L"rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    out.resize(size_t(std::max(0L, std::ftell(f))));
    std::fseek(f, 0, SEEK_SET);
    out.resize(std::fread(out.data(), 1, out.size(), f));
    std::fclose(f);
    return true;
  };
  const bool spirv = g_spirv.load();
  if (!read(file_name(hash, vertex, FinalExtension()), code)) return false;
  std::vector<uint8_t> text;
  if (read(file_name(hash, vertex, L"cbsize"), text)) {
    unsigned v = 0;
    if (std::sscanf(std::string(text.begin(), text.end()).c_str(), "%u", &v) == 1) cb_bytes = std::min<uint32_t>(v, cb_bytes);
  }
  std::string check;
  if (read(file_name(hash, vertex, spirv ? L"check.spv" : L"check.dxil"), text)) check = " " + std::string(text.begin(), text.end());
  uint32_t checked = cb_bytes;
  if (shader_file::Whole(code, spirv, check, checked)) {
    cb_bytes = std::min(checked, cb_bytes);
    return true;
  }
  // Request translates it again, over the damaged file.
  Pool& p = pool();
  bool first;
  {
    std::lock_guard lock(p.mutex);
    first = p.damaged.insert(hash ^ (spirv ? 0x5350495256ull : 0)).second;
  }
  if (first) REXKRNL_WARN("GENATIVE shader {:016X}: its file in the cache is damaged, translating it again", hash);
  return false;
}

void Refused(uint64_t hash, bool vertex) {
  const bool spirv = g_spirv.load();
  const std::wstring file = file_name(hash, vertex, FinalExtension());
  if (file_exists(file_name(hash, vertex, spirv ? L"check.spv" : L"check.dxil")) || !file_exists(file)) return;
  delete_file(file);
  REXKRNL_WARN("GENATIVE shader {:016X}: the graphics driver refused it and its file has no checksum; the next start "
               "translates it again", hash);
}

bool CompileDxil(const std::string& source, const wchar_t* profile, std::vector<uint8_t>& dxil, std::string& errors) {
  Dxc dxc;
  return dxc.compile(source, profile, dxil, errors, g_spirv.load());
}

void SetSpirv(bool spirv) { g_spirv = spirv; }
bool Spirv() { return g_spirv.load(); }
const wchar_t* FinalExtension() { return g_spirv.load() ? L"final.spv" : L"final.dxil"; }

bool Wait(uint64_t hash) {
  Pool& p = pool();
  std::unique_lock lock(p.mutex);
  const auto it = p.jobs.find(hash ^ (g_spirv.load() ? 0x5350495256ull : 0));
  if (it == p.jobs.end()) return false;
  const std::shared_ptr<Job> job = it->second;
  // A translation that runs away (see kSkip) would hold the game here for good:
  // say which one, every few seconds, so it can be found and skipped.
  int waited_s = 0;
  while (!p.finished.wait_for(lock, std::chrono::seconds(5), [&] { return job->done; })) {
    waited_s += 5;
    REXKRNL_WARN("GENATIVE shader {:016X}: still translating after {} s", hash, waited_s);
  }
  return job->ok;
}

}  // namespace ge::native_shaders
