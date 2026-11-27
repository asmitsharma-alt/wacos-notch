#define NOMINMAX
#include <windows.h>
#include <compressapi.h>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool ReadAll(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = static_cast<size_t>(in.tellg());
    out.resize(sz);
    in.seekg(0, std::ios::beg);
    return sz == 0 || static_cast<bool>(in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz)));
}

bool CompressLzms(const std::vector<uint8_t>& raw, std::vector<uint8_t>& comp) {
    COMPRESSOR_HANDLE handle = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &handle)) return false;

    SIZE_T needed = 0;
    Compress(handle, raw.data(), raw.size(), nullptr, 0, &needed);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed == 0) {
        CloseCompressor(handle);
        return false;
    }
    comp.resize(needed);
    SIZE_T actual = 0;
    const BOOL ok = Compress(handle, raw.data(), raw.size(), comp.data(), comp.size(), &actual);
    CloseCompressor(handle);
    if (!ok) return false;
    comp.resize(actual);
    return true;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) {
        std::fprintf(stderr, "Usage: payload_packer <out.bin> <name1=path1> [<name2=path2> ...]\n");
        return 1;
    }

    const fs::path outPath = argv[1];
    fs::create_directories(outPath.parent_path());

    struct PackedItem {
        std::string name;
        uint64_t rawSize = 0;
        std::vector<uint8_t> comp;
    };
    std::vector<PackedItem> items;

    for (int i = 2; i < argc; ++i) {
        std::wstring spec = argv[i];
        const auto eq = spec.find(L'=');
        if (eq == std::wstring::npos || eq == 0 || eq + 1 >= spec.size()) {
            std::fwprintf(stderr, L"Invalid spec: %ls\n", argv[i]);
            return 1;
        }
        std::wstring wName = spec.substr(0, eq);
        fs::path srcPath = spec.substr(eq + 1);
        int utf8Len = WideCharToMultiByte(CP_UTF8, 0, wName.c_str(), static_cast<int>(wName.size()), nullptr, 0, nullptr, nullptr);
        std::string utf8Name(static_cast<size_t>(utf8Len), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wName.c_str(), static_cast<int>(wName.size()), utf8Name.data(), utf8Len, nullptr, nullptr);

        std::vector<uint8_t> raw, comp;
        if (!ReadAll(srcPath, raw)) {
            std::fwprintf(stderr, L"Failed to read input: %ls\n", srcPath.c_str());
            return 1;
        }
        if (!CompressLzms(raw, comp)) {
            std::fwprintf(stderr, L"Failed to compress: %ls (%lu)\n", srcPath.c_str(), GetLastError());
            return 1;
        }
        items.push_back({ std::move(utf8Name), static_cast<uint64_t>(raw.size()), std::move(comp) });
    }

    fs::path tmpPath = outPath;
    tmpPath += L".tmp";
    std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::fwprintf(stderr, L"Failed to open output: %ls\n", outPath.c_str());
        return 1;
    }

    constexpr uint32_t kMagic = 0x50544E57u;  // "WNTP"
    const uint32_t count = static_cast<uint32_t>(items.size());
    out.write(reinterpret_cast<const char*>(&kMagic), sizeof(kMagic));
    out.write(reinterpret_cast<const char*>(&count), sizeof(count));

    for (const auto& item : items) {
        const uint32_t nameLen = static_cast<uint32_t>(item.name.size());
        const uint64_t compSize = static_cast<uint64_t>(item.comp.size());
        out.write(reinterpret_cast<const char*>(&nameLen), sizeof(nameLen));
        out.write(reinterpret_cast<const char*>(&item.rawSize), sizeof(item.rawSize));
        out.write(reinterpret_cast<const char*>(&compSize), sizeof(compSize));
        out.write(item.name.data(), static_cast<std::streamsize>(nameLen));
        out.write(reinterpret_cast<const char*>(item.comp.data()), static_cast<std::streamsize>(compSize));
    }
    out.flush();
    if (!out) return 1;
    out.close();

    std::error_code ec;
    fs::rename(tmpPath, outPath, ec);
    if (ec) {
        fs::remove(outPath, ec);
        fs::rename(tmpPath, outPath, ec);
    }
    return ec ? 1 : 0;
}
