// Rom.hpp - ROM validation and "ROM appended to the exe" handling. Pure C++11, no OS calls.
#ifndef SMB_ROM_HPP
#define SMB_ROM_HPP

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace rom
{

// Super Mario Bros. (NES): 16 byte iNES header + 32 KiB PRG + 8 KiB CHR.
// The game logic and its data are part of this program; only the graphics (CHR) are read
// from the user's own ROM file.
static const size_t MIN_SIZE = 16 + 32768 + 8192;
static const size_t MAX_SIZE = 4u * 1024u * 1024u;

/** Checks that the data looks like a Super Mario Bros. iNES ROM. */
inline bool validate(const std::vector<uint8_t>& d, std::string& why)
{
    if (d.size() < 16 || d[0] != 'N' || d[1] != 'E' || d[2] != 'S' || d[3] != 0x1A)
    {
        why = "It is not an iNES (.nes) file.";
        return false;
    }
    if (d.size() < MIN_SIZE || d[4] != 2 || d[5] != 1)
    {
        why = "It is not the Super Mario Bros. ROM (expected 32 KB program + 8 KB graphics).";
        return false;
    }
    return true;
}

static const char TRAILER_MAGIC[8] = { 'S', 'M', 'B', 'R', 'O', 'M', '0', '1' };
static const size_t TRAILER_SIZE = 16;   // magic(8) + size(4) + checksum(4)

inline uint32_t checksum(const uint8_t* p, size_t n)
{
    uint32_t h = 2166136261u;                // FNV-1a
    for (size_t i = 0; i < n; i++)
    {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

inline uint32_t readLE32(const uint8_t* p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

inline void writeLE32(std::vector<uint8_t>& v, uint32_t x)
{
    for (int i = 0; i < 4; i++)
    {
        v.push_back((uint8_t)(x >> (8 * i)));
    }
}

/** If a ROM is appended to the executable image, returns its size (otherwise 0). */
inline size_t embeddedSize(const std::vector<uint8_t>& exe)
{
    if (exe.size() < TRAILER_SIZE)
    {
        return 0;
    }
    const uint8_t* t = &exe[exe.size() - TRAILER_SIZE];
    if (memcmp(t, TRAILER_MAGIC, 8) != 0)
    {
        return 0;
    }
    size_t size = readLE32(t + 8);
    if (size == 0 || size > MAX_SIZE || size + TRAILER_SIZE > exe.size())
    {
        return 0;
    }
    const uint8_t* data = &exe[exe.size() - TRAILER_SIZE - size];
    if (checksum(data, size) != readLE32(t + 12))
    {
        return 0;
    }
    return size;
}

inline bool extractEmbedded(const std::vector<uint8_t>& exe, std::vector<uint8_t>& out)
{
    size_t size = embeddedSize(exe);
    if (size == 0)
    {
        return false;
    }
    out.assign(exe.end() - TRAILER_SIZE - size, exe.end() - TRAILER_SIZE);
    return true;
}

/** The executable without any appended ROM. */
inline std::vector<uint8_t> stripEmbedded(const std::vector<uint8_t>& exe)
{
    size_t size = embeddedSize(exe);
    if (size == 0)
    {
        return exe;
    }
    return std::vector<uint8_t>(exe.begin(), exe.end() - TRAILER_SIZE - size);
}

/** A copy of the executable with the ROM appended (Windows ignores data after the image). */
inline std::vector<uint8_t> makeStandalone(const std::vector<uint8_t>& exe, const std::vector<uint8_t>& romData)
{
    std::vector<uint8_t> out = stripEmbedded(exe);
    out.insert(out.end(), romData.begin(), romData.end());
    out.insert(out.end(), TRAILER_MAGIC, TRAILER_MAGIC + 8);
    writeLE32(out, (uint32_t)romData.size());
    writeLE32(out, checksum(romData.empty() ? NULL : &romData[0], romData.size()));
    return out;
}

} // namespace rom

#endif
