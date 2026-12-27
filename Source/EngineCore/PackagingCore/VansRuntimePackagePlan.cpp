#include "VansRuntimePackagePlan.h"
#include "../SceneCore/VansPackagedResourcePlan.h"
#include "../AssetCore/Storage/VansFileStorage.h"

#include "../Util/VansLog.h"
#include <Windows.h>
#include <DbgHelp.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace Vans
{
namespace
{
namespace fs = std::filesystem;

std::string Lower(std::string text)
{
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// A generic Shipping binary can serve any project. A branded one must match
// the project being cooked. Never use an arbitrary path from a PE resource.
fs::path ShippingLauncherName(const fs::path& launcher, const std::string& project)
{
    DWORD unused = 0;
    const auto size = GetFileVersionInfoSizeW(launcher.c_str(), &unused);
    std::vector<char> bytes(size);
    if (!size || !GetFileVersionInfoW(launcher.c_str(), 0, size, bytes.data()))
        throw std::runtime_error("Missing launcher metadata. Rebuild with -Shipping");
    const auto field = [&](const wchar_t* key) -> std::wstring {
        void* value = nullptr;
        UINT length = 0;
        if (!VerQueryValueW(bytes.data(), key, &value, &length) || !length)
            throw std::runtime_error("Incomplete Shipping launcher metadata");
        return static_cast<const wchar_t*>(value);
    };
    const auto product = field(L"\\StringFileInfo\\040904B0\\ProductName");
    const auto filename = field(L"\\StringFileInfo\\040904B0\\OriginalFilename");
    if (product == L"ForestGame" && filename == launcher.filename().native())
        return launcher.filename();
    if (product != fs::u8path(project).native())
        throw std::runtime_error("Launcher product does not match projectName");
    const auto name = fs::u8path(project + ".exe");
    fs::path normalized;
    if (name.has_parent_path() || VansNormalizeContentEntry(name, normalized) || normalized != name ||
        filename != name.native())
        throw std::runtime_error("Invalid product filename. Rebuild with -Shipping -ProductProject");
    return name;
}

void CheckCompact(const VansPackagedResourcePlan& plan, VansGraphics::VansUpscalerBackend backend)
{
    if (backend == VansGraphics::VansUpscalerBackend::DLSS)
        throw std::runtime_error("Compact runtime cannot satisfy the selected DLSS backend");
    const auto& resources = plan.resourcePlan;
    if (!resources.videos.empty())
        throw std::runtime_error("Compact runtime does not support video: " + resources.videos.front().assetGuid);

    std::unordered_set<std::string> cooked;
    for (const auto& asset : plan.assetIndex)
    {
        if (asset.type == "video")
            throw std::runtime_error("Compact runtime cannot load video asset " + asset.guid);
        if (asset.type != "audio") continue;
        if (asset.missing || asset.artifactFormat != "imported" ||
            fs::u8path(asset.artifactPath).extension() != ".flac")
            throw std::runtime_error("Compact runtime requires cooked FLAC audio: " + asset.guid);
        cooked.insert(asset.guid);
    }
    for (const auto& audio : resources.audios)
        if (audio.playMode != "static" || !cooked.count(audio.assetGuid))
            throw std::runtime_error("Compact runtime requires static cooked audio: " + audio.name);
}

// 仅映射资源，不执行入口，也不借打包机的搜索路径补齐依赖。
void CheckRuntimeManifest(const fs::path& library, const std::string& bytes)
{
    const auto module = LoadLibraryExW(library.c_str(), nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!module) throw std::runtime_error("Cannot map runtime " + library.u8string());
    const auto resource = FindResourceW(module, L"FOREST_DEPENDENCIES", MAKEINTRESOURCEW(10));
    const auto loaded = resource ? LoadResource(module, resource) : nullptr;
    const auto* data = loaded ? LockResource(loaded) : nullptr;
    const bool matches = data && SizeofResource(module, resource) == bytes.size() &&
        std::memcmp(data, bytes.data(), bytes.size()) == 0;
    FreeLibrary(module);
    if (!matches) throw std::runtime_error("Runtime dependency manifest mismatch: " + library.u8string());
}

void CheckSymbols(const fs::path& image, fs::path pdb)
{
    pdb.replace_extension(".pdb");
    SYMSRV_INDEX_INFOW binary{sizeof(binary)}, symbols{sizeof(symbols)};
    if (!SymSrvGetFileIndexInfoW(image.c_str(), &binary, 0) ||
        !SymSrvGetFileIndexInfoW(pdb.c_str(), &symbols, 0) ||
        binary.guid == GUID{} || binary.guid != symbols.guid || binary.age != symbols.age ||
        pdb.filename() != fs::path(binary.pdbfile))
        throw std::runtime_error("Missing or mismatched private symbols for " + image.u8string());
    wchar_t id[40];
    StringFromGUID2(binary.guid, id, 40);
    VANS_LOG("[PackageSymbols] " << image.filename().u8string() << " " << pdb.filename().u8string()
        << " " << fs::path(id).u8string() << " age=" << binary.age);
}

// 从文件原始节表读取导入名。不加载被检查的插件，不信任 RVA 或 PE 中的长度。
class Image
{
public:
    explicit Image(const fs::path& file)
    {
        std::string error;
        if (!VansFileStorage::ReadAllBytes(file, bytes, error)) throw std::runtime_error(error);
        const auto dos = Read<IMAGE_DOS_HEADER>(0);
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0) Invalid();
        const auto pe = Read<IMAGE_NT_HEADERS64>(dos.e_lfanew);
        if (pe.Signature != IMAGE_NT_SIGNATURE || pe.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
            pe.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
            pe.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) ||
            pe.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT ||
            pe.FileHeader.NumberOfSections > 96) Invalid();
        subsystem = pe.OptionalHeader.Subsystem;
        auto offset = dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + pe.FileHeader.SizeOfOptionalHeader;
        for (unsigned i = 0; i < pe.FileHeader.NumberOfSections; ++i, offset += sizeof(IMAGE_SECTION_HEADER))
            sections.push_back(Read<IMAGE_SECTION_HEADER>(offset));
        Imports(pe.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT], false);
        Imports(pe.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT], true);
    }
    WORD subsystem;
    struct Import { std::string name; bool delayed; };
    std::vector<Import> imports;

private:
    std::string bytes;
    std::vector<IMAGE_SECTION_HEADER> sections;
    [[noreturn]] static void Invalid() { throw std::runtime_error("Invalid x64 PE image or import directory"); }

    template<class T> T Read(std::size_t offset) const
    {
        if (offset > bytes.size() || sizeof(T) > bytes.size() - offset) Invalid();
        T value;
        std::memcpy(&value, bytes.data() + offset, sizeof(T));
        return value;
    }

    std::string_view Section(std::uint64_t rva) const
    {
        for (const auto& section : sections)
        {
            if (rva < section.VirtualAddress) continue;
            const auto delta = rva - section.VirtualAddress;
            if (delta >= section.SizeOfRawData) continue;
            const auto offset = section.PointerToRawData + delta;
            const auto size = section.SizeOfRawData - delta;
            if (offset > bytes.size() || size > bytes.size() - offset) Invalid();
            return std::string_view(bytes).substr(offset, size);
        }
        Invalid();
    }

    void Imports(IMAGE_DATA_DIRECTORY dir, bool delayed)
    {
        if (!dir.VirtualAddress && !dir.Size) return;
        if (!dir.VirtualAddress) Invalid();
        const auto raw = Section(dir.VirtualAddress);
        const std::size_t stride = delayed ? 32 : sizeof(IMAGE_IMPORT_DESCRIPTOR);
        const auto limit = std::min<std::size_t>(dir.Size, raw.size());
        for (std::size_t pos = 0; pos + stride <= limit; pos += stride)
        {
            const auto* entry = raw.data() + pos;
            if (std::all_of(entry, entry + stride, [](char c){ return !c; })) return;
            DWORD rva;
            std::memcpy(&rva, entry + (delayed ? 4 : offsetof(IMAGE_IMPORT_DESCRIPTOR, Name)), sizeof(rva));
            const auto name = Section(rva);
            const auto end = name.find('\0');
            if (!end || end > 255 || name.substr(0, end).find_first_of("/\\:") != std::string_view::npos) Invalid();
            imports.push_back({Lower(std::string(name.substr(0, end))), delayed});
        }
        Invalid();
    }
};
}

bool VansRuntimePackagePlan::Resolve(VansRuntimeProfile selection, VansGraphics::VansUpscalerBackend backend,
    const VansPackagedResourcePlan& content, const fs::path& source, const std::string& project, std::string& error,
    const VansGraphics::VansPathTracingConfig& tracing)
{
    try
    {
        error.clear();
        VansRuntimePackagePlan plan;
        const bool compact = selection == VansRuntimeProfile::Compact;
        plan.profile = compact ? "compact" : "full";
        if (compact) CheckCompact(content, backend);
        if (!source.empty())
        {
            const std::string base = compact ? "ForestRuntimeCompact" : "ForestRuntime";
            const auto manifest = source / (base + "Dependencies.txt");
            std::string bytes;
            if (!VansFileStorage::ReadAllBytes(manifest, bytes, error))
                throw std::runtime_error("Cannot read runtime dependency manifest " + manifest.u8string() + ": " + error);
            if (bytes.rfind("# " + base + "Dependencies ", 0) != 0)
                throw std::runtime_error("Wrong runtime profile for " + manifest.u8string());
            plan.manifest = bytes;
            if (bytes.substr(0, bytes.find('\n')).find(" Shipping") != std::string::npos)
                plan.shippingLauncher = ShippingLauncherName(source / "ForestGameLauncher.exe", project);
            plan.files = {{"ForestGameLauncher.exe", "ForestGameLauncher.exe"},
                          {base + ".dll", "ForestRuntime.dll"}, {"Zstd-LICENSE.txt", "Zstd-LICENSE.txt"}};
            std::set<std::string> seen;
            for (const auto& file : plan.files) seen.insert(Lower(file.destination.generic_u8string()));
            bool hasDll = false;
            const bool relax = tracing.mode==VansGraphics::VansRenderMode::PathTracing &&
                tracing.realtime.denoiser==VansGraphics::VansPathDenoiser::NRDRelax;
            std::istringstream stream(bytes);
            std::string line;
            while (std::getline(stream, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty() || line.front() == '#') continue;
                const auto separator = line.find('|');
                const auto kind = line.substr(0, separator);
                fs::path path;
                if (separator == std::string::npos || (kind != "dll" && kind != "notice" && kind != "exclude" && kind != "nrc") ||
                    VansNormalizeContentEntry(fs::u8path(line.substr(separator + 1)), path) ||
                    (kind != "notice" && ((kind=="nrc" ? path.parent_path()!="NRC" : path.has_parent_path()) ||
                        Lower(path.extension().string()) != ".dll")) ||
                    !seen.insert(Lower(path.generic_u8string())).second)
                    throw std::runtime_error("Invalid or duplicate runtime dependency " + line);
                if (kind == "exclude" || (kind=="nrc" && !tracing.RequestsNRC()) || (path=="NRD.dll" && !relax))
                {
                    if (kind!="nrc" || path.filename()=="NRC_Vulkan.dll") plan.excluded.insert(Lower(path.filename().string()));
                    continue;
                }
                if (kind=="nrc" && !fs::is_regular_file(source/path))
                    throw std::runtime_error("NRC is selected. Build ForestNRCRuntime before packaging: " + path.u8string());
                hasDll |= kind == "dll";
                plan.files.push_back({path, path});
            }
            if (!hasDll) throw std::runtime_error("Empty runtime dependency manifest");
        }
        *this = std::move(plan);
        return true;
    }
    catch (const std::exception& e) { error = e.what(); return false; }
}

bool VansRuntimePackagePlan::ValidateImports(const fs::path& root, const fs::path& source,
    std::string& error) const
{
    fs::path current;
    try
    {
        const bool shipping = !shippingLauncher.empty();
        if (shipping)
        {
            for (const auto& file : files)
                if (file.destination == "ForestGameLauncher.exe" || file.destination == "ForestRuntime.dll" ||
                    file.destination.parent_path() == "Plugins")
                    CheckSymbols(root / file.destination, source / file.source);
        }
        current = root / "ForestRuntime.dll";
        CheckRuntimeManifest(current, manifest);
        // 扫描所有发布入口（含独立插件与项目部署 DLL），查每条边即覆盖传递依赖。
        // Windows / Vulkan 由系统提供，VC Runtime 由发行介质负责，不搜索开发机 PATH。
        static const std::set<std::string> platform = {
            "advapi32.dll", "avrt.dll", "bcrypt.dll", "cfgmgr32.dll", "comdlg32.dll",
            "comctl32.dll", "crypt32.dll", "d2d1.dll", "d3d12.dll", "dbghelp.dll",
            "dwrite.dll", "dxgi.dll", "gdi32.dll", "gdiplus.dll", "iphlpapi.dll",
            "kernel32.dll", "msvcrt.dll", "ntdll.dll", "ole32.dll", "oleaut32.dll",
            "rpcrt4.dll", "secur32.dll", "shell32.dll", "shlwapi.dll", "user32.dll",
            "usp10.dll", "version.dll", "vulkan-1.dll", "winhttp.dll", "winmm.dll",
            "ws2_32.dll", "wintrust.dll", "imm32.dll", "setupapi.dll", "uxtheme.dll",
            "msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "vcruntime140.dll",
            "vcruntime140_1.dll", "msvcp140d.dll", "vcruntime140d.dll",
            "vcruntime140_1d.dll", "ucrtbased.dll", "msvcp140_1d.dll", "msvcp140_2d.dll"
        };
        for (const auto& entry : fs::recursive_directory_iterator(root))
        {
            current = entry.path();
            const auto ext = Lower(current.extension().string());
            if (ext != ".dll" && ext != ".exe") continue;
            const auto owner = Lower(current.filename().string());
            if (excluded.count(owner))
                throw std::runtime_error("Excluded library reintroduced into " + profile + " runtime");
            const Image image(current);
            if (owner == "forestgamelauncher.exe" &&
                image.subsystem != (shipping ? IMAGE_SUBSYSTEM_WINDOWS_GUI : IMAGE_SUBSYSTEM_WINDOWS_CUI))
                throw std::runtime_error("Launcher and runtime build modes differ");
            for (const auto& dep : image.imports)
            {
                // Only these two guarded imports in the runtime are optional. The
                // loader resolves the selected NRC package from its own directory.
                if (dep.delayed && owner=="forestruntime.dll" &&
                    (dep.name=="nrd.dll" || dep.name=="nrc_vulkan.dll") &&
                    (excluded.count(dep.name) || (dep.name=="nrc_vulkan.dll" && fs::is_regular_file(root/"NRC"/dep.name))))
                    continue;
                if (platform.count(dep.name) || dep.name.rfind("api-ms-win-", 0) == 0 ||
                    dep.name.rfind("ext-ms-win-", 0) == 0 ||
                    (dep.delayed && owner == "sl.common.dll" && dep.name == "nvlowlatencyvk.dll"))
                    continue;
                if (fs::is_regular_file(current.parent_path() / dep.name) ||
                    fs::is_regular_file(root / dep.name)) continue;
                throw std::runtime_error(std::string(dep.delayed ? "Missing delayed import " : "Missing import ") + dep.name);
            }
        }
        return true;
    }
    catch (const std::exception& e)
    {
        error = current.generic_u8string() + ": " + e.what();
        return false;
    }
}
}
