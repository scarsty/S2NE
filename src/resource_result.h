#pragma once
#include "FakeJson.h"
#include "resource_bundle.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <vector>
namespace s2ne
{
inline unsigned word(const auto& bytes, size_t position) { return unsigned(bytes.at(position)) | (unsigned(bytes.at(position + 1)) << 8); }
inline unsigned dword(const auto& bytes, size_t position) { return word(bytes, position) | (word(bytes, position + 2) << 16); }
inline uint32_t read_le(std::span<const uint8_t> bytes, size_t position, unsigned width)
{
    uint32_t value = 0;
    for (unsigned i = 0; i < width; ++i)
    {
        value |= uint32_t(bytes[position + i]) << (8 * i);
    }
    return value;
}
inline void write_le(std::span<uint8_t> bytes, size_t position, uint32_t value, unsigned width)
{
    for (unsigned i = 0; i < width; ++i)
    {
        bytes[position + i] = uint8_t(value >> (8 * i));
    }
}
inline constexpr uint8_t vga_to_u8(uint8_t value) { return value >= 63 ? 255 : uint8_t(unsigned(value) * 255u / 63u); }
inline void put_palette_pixel(std::vector<uint8_t>& image, const auto& palette, int x, int y, unsigned color)
{
    if (x < 0 || x >= 640 || y < 0 || y >= 480) { return; }
    const size_t p = (size_t(y) * 640 + size_t(x)) * 4;
    for (unsigned k = 0; k < 3; ++k) { image[p + k] = vga_to_u8(palette.at(color * 3 + k)); }
    image[p + 3] = 255;
}
inline constexpr uint8_t blend_channel(unsigned src, uint8_t dst, unsigned alpha)
{
    return uint8_t((src * alpha + unsigned(dst) * (255u - alpha) + 127u) / 255u);
}
inline size_t pal_bin_offset(const auto& pal, unsigned id) { return size_t(dword(pal, 848 + (id - 1) * 8) - 11 - (id - 1)); }
inline size_t pal_cel_offset(const auto& pal, unsigned id) { return size_t(dword(pal, 808 + 8 * (64 + id - 1)) - 10 - (id - 1)); }
std::filesystem::path default_content_root(const std::filesystem::path& root);
std::filesystem::path content_installation_root(const std::filesystem::path& root);
std::filesystem::path resolve_content_file(const std::filesystem::path& root, const std::filesystem::path& relative);
std::filesystem::path stage_content_file(const std::filesystem::path& root, const std::filesystem::path& relative);
enum class ContentPack
{
    ne,
    dr,
    s1
};
Result<std::optional<FakeJson>> read_content_manifest(const std::filesystem::path& root);
ContentPack content_pack(const FakeJson& manifest);
ContentPack content_pack(const std::filesystem::path& root);
bool is_s1_content(const std::filesystem::path& root);
Result<std::span<const uint8_t>> pcx_palette(std::span<const uint8_t> bytes, const char* context = "PCX");
struct DecodedPcx
{
    unsigned width{}, height{};
    std::vector<uint8_t> pixels;
    std::vector<uint8_t> palette;
};
Result<DecodedPcx> decode_pcx_8bit(std::span<const uint8_t> bytes, const char* context = "PCX");
Result<std::vector<uint8_t>> read_resource(const std::filesystem::path& path);
Result<SharedBytes> read_shared_resource(const std::filesystem::path& path, ResourceDomain domain = ResourceDomain::primary);
class ResourceReader
{
    std::span<const uint8_t> bytes_;
    std::optional<Error> error_;

public:
    explicit ResourceReader(std::span<const uint8_t> bytes);
    bool extent(size_t position, size_t count);
    unsigned number(size_t position, unsigned count = 2);
    size_t pal_bin_offset(unsigned id, const char* message = "Invalid BIN resource address");
    size_t pal_cel_offset(unsigned id, const char* message = "Invalid CEL resource address");
    void reject(std::string message);
    explicit operator bool() const;
    const Error& error() const;
};
struct CombatResources
{
    SharedBytes bin, pal;
    size_t config{};
    std::array<int, 256> config_values{};
};
Result<CombatResources> read_combat_resources(const std::filesystem::path& root);
}    //namespace s2ne
