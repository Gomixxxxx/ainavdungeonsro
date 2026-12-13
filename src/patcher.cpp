#include "windows.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
constexpr std::uint32_t image_base = 0x400000;
constexpr std::uint32_t stuck_branch = 0x5599F3;
constexpr std::uint32_t idle_branch = 0x559A5C;
constexpr std::uint32_t release_nest = 0x53FD40;
constexpr std::uint32_t send_warp = 0x541110;
constexpr std::uint32_t mob_vtable = 0xAEDDAC;
constexpr std::uint32_t is_monster = 0x482600;
constexpr std::uint32_t life_state = 0x485EE0;

struct Signature {
    std::uint32_t address;
    std::string_view bytes;
};

// The patch assumes these instructions and object layouts at the preferred image base.
constexpr Signature signatures[] = {
    {0x5599C0,
     "55 8b ec 83 e4 f8 83 ec 18 53 55 56 57 8b e9 8b 45 04 8b 48 04 8b "
     "11 8b 42 38 ff d0 83 f8 01 74 1c 8b 4d 04 8b 49 04 8b 11 8b 42 3c "
     "ff d0 83 f8 01 74 0a"},
    {0x559A5C,
     "8b 75 04 33 db 6a 00 8d 7b 01 e8 c5 64 fe ff 5f 8d 43 02 5e 5d 5b "
     "8b e5 5d c2 08 00"},
    {0x53FD40,
     "8b 46 30 53 33 db 3b c3 74 1a 57 8b 38 8b 06 8b 50 24 8b ce ff d2 "
     "8b 4e 30 8b 57 10 50 8b 46 04 50 ff d2 5f 89 5e 30 88 9e 48 01 00 "
     "00 5b c3"},
    {0x541110,
     "53 56 8b f0 8b 4e 04 8b 01 8b 90 c0 04 00 00 57 ff d2 83 f8 01 75 "
     "0b 8b 5e 04 83 c3 24 e8 ae fd ff ff 8b 4e 04 b8 00 80 00 00 66 85 "
     "81 84 00 00 00 75 1e 85 44 24 18 74 18 68 3c 83 af 00 68 01 00 00 "
     "02 e8 e8 54 3f 00 83 c4 08 5f 5e 5b c2 18 00 8b 16 8b 42 14 68 22 "
     "70 00 00 8b ce ff d0 8b f8 8d 4c 24 10 51 b8 18 00 00 00 8b cf e8 "
     "0e 2f ec ff 8b 16 8b 42 04 57 8b ce ff d0 5f 5e 5b c2 18 00"},
    {0x53FF30,
     "51 85 ff 55 8b 6c 24 0c 7c 05 83 ff 10 7c 05 e8 1c 4c 42 00 8b 8e "
     "90 00 00 00"},
    {0x482600,
     "51 57 8b c1 8d 7c 24 06 e8 83 36 00 00 0f b7 00 a8 02 5f 74 27 8a "
     "c8 80 e1 1c 80 f9 04 75 1d 8a d0 80 e2 60 80 fa 40 75 13 25 80 07 "
     "00 00 3d 80 00 00 00 75 07 b8 01 00 00 00 59 c3 33 c0 59 c3"},
    {0x485EE0,
     "8b 41 30 8a 00 c3"},
    {0x4C0F46,
     "c7 06 ac dd ae 00"},
    {0x53F2C9,
     "8b 44 24 14 85 c0 89 7e 04 89 46 30 74 05 83 c0 10 eb 04"},
    {0x5604D5,
     "8b 46 08 66 8b 48 0c 66 89 4e 18 8b 50 10 83 c0 10 89 56 1c 8b 48 "
     "04 89 4e 20 8b 50 08 8b 0d 7c 38 cc 00 57 89 56 24 8b 01 8b 50 2c "
     "6a 00 8d 7e 10 57 ff d2 85 c0"},
};

unsigned nibble(char ch)
{
    return static_cast<unsigned>(ch <= '9' ? ch - '0' : ch - 'a' + 10);
}

Bytes hex(std::string_view text)
{
    Bytes bytes;
    for (std::size_t i = 0; i + 1 < text.size(); i += 3)
        bytes.push_back(static_cast<std::uint8_t>((nibble(text[i]) << 4) | nibble(text[i + 1])));
    return bytes;
}

std::uint32_t load(const Bytes& bytes, std::size_t at, unsigned count)
{
    if (at > bytes.size() || count > bytes.size() - at)
        throw std::runtime_error("Cabecera PE truncada.");
    std::uint32_t value = 0;
    for (unsigned i = 0; i < count; ++i)
        value |= static_cast<std::uint32_t>(bytes[at + i]) << (8 * i);
    return value;
}

void save(Bytes& bytes, std::size_t at, std::uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        bytes.at(at + i) = static_cast<std::uint8_t>(value >> (8 * i));
}

Bytes recovery_code(std::uint32_t address)
{
    Bytes code;
    std::vector<std::pair<std::size_t, std::uint32_t>> jumps;
    constexpr auto release_label = std::numeric_limits<std::uint32_t>::max();
    constexpr auto warp_label = release_label - 1;
    const auto emit = [&](std::string_view bytes) {
        const auto decoded = hex(bytes);
        code.insert(code.end(), decoded.begin(), decoded.end());
    };
    const auto branch = [&](std::string_view opcode, std::uint32_t target) {
        emit(opcode);
        jumps.emplace_back(code.size(), target);
        code.resize(code.size() + 4);
    };

    emit("8b 75 04 8b 5e 30 85 db");                 // Load tactics and nest.
    branch("0f 84", release_label);
    emit("8b 4e 04 8b 01 ff 50 28 83 f8 01");        // IsMonster.
    branch("0f 85", release_label);
    emit("8b 4e 04 8b 01 ff 90 f8 00 00 00 3c 01");  // GetLifeState.
    branch("0f 85", release_label);

    // Keep a live monster's nest slot, even if its home cannot be used.
    emit("83 7b 10 00");                             // Home navigation cell.
    branch("0f 84", idle_branch);
    emit("0f b7 43 18 66 85 c0");                    // Home region.
    branch("0f 84", idle_branch);
    emit("8b 4e 04 0f b7 89 84 00 00 00 66 39 c8");   // Current region.
    branch("0f 84", warp_label);
    emit("09 c8 a9 00 80 00 00");                    // Different dungeon regions are invalid.
    branch("0f 85", idle_branch);

    const auto warp = address + static_cast<std::uint32_t>(code.size());
    emit("ff 73 24 ff 73 20 ff 73 1c ff 73 18 ff 73 14 ff 73 10 8b c6");
    branch("e8", send_warp);                         // EAX holds tactics. Stack holds the 24-byte place.
    branch("e9", idle_branch);

    const auto release = address + static_cast<std::uint32_t>(code.size());
    branch("e8", release_nest);
    branch("e9", idle_branch);
    for (const auto& jump : jumps) {
        auto target = jump.second;
        if (target == warp_label)
            target = warp;
        else if (target == release_label)
            target = release;
        save(code, jump.first, target - (address + static_cast<std::uint32_t>(jump.first) + 4));
    }
    return code;
}

struct Section {
    std::string name;
    std::size_t header;
    std::uint32_t size;
    std::uint32_t rva;
    std::uint32_t length;
    std::uint32_t offset;
    std::uint32_t flags;
};

bool overlaps(std::uint32_t start, std::uint32_t size, std::uint32_t other, std::uint32_t other_size)
{
    return size && other_size && start < std::uint64_t(other) + other_size
        && other < std::uint64_t(start) + size;
}

std::size_t require_bytes(const Bytes& image, const Section& section, std::uint32_t address,
                          const Bytes& expected)
{
    const auto rva = address - image_base;
    const auto extent = std::min(section.size, section.length);
    if (rva < section.rva || std::uint64_t(rva - section.rva) + expected.size() > extent)
        throw std::runtime_error("Una rutina requerida queda fuera de su sección PE.");
    const auto offset = section.offset + rva - section.rva;
    if (!std::equal(expected.begin(), expected.end(), image.begin() + offset)) {
        char location[16]{};
        sprintf_s(location, "0x%08X", address);
        throw std::runtime_error(std::string("La versión no coincide en ") + location + ".");
    }
    return offset;
}

void update_checksum(Bytes& image, std::size_t offset)
{
    save(image, offset, 0);
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < image.size(); i += 2) {
        sum += image[i];
        if (i + 1 < image.size())
            sum += static_cast<unsigned>(image[i + 1]) << 8;
        sum = (sum & 0xffff) + (sum >> 16);
    }
    save(image, offset, (sum & 0xffff) + (sum >> 16) + static_cast<std::uint32_t>(image.size()));
}

void patch(Bytes& image)
{
    if (image.size() < 64 || load(image, 0, 2) != 0x5a4d)
        throw std::runtime_error("El archivo no es un ejecutable PE.");
    const auto pe = load(image, 0x3c, 4);
    if (pe < 64 || std::uint64_t(pe) + 24 > image.size() || load(image, pe, 4) != 0x4550)
        throw std::runtime_error("La cabecera PE es inválida.");
    const auto count = load(image, pe + 6, 2);
    const auto optional_size = load(image, pe + 20, 2);
    const auto characteristics = load(image, pe + 22, 2);
    const auto optional = pe + 24;
    const auto table = std::uint64_t(optional) + optional_size;
    if (optional_size < 96 || !count || count > 96 || table + 40 * count > image.size())
        throw std::runtime_error("La tabla de secciones PE es inválida.");
    if (load(image, pe + 4, 2) != 0x14c || load(image, optional, 2) != 0x10b
        || load(image, optional + 28, 4) != image_base || (characteristics & 0x2003) != 3)
        throw std::runtime_error("Se requiere el GameServer legacy x86 con la distribución compatible.");

    const auto image_size = load(image, optional + 56, 4);
    const auto header_size = load(image, optional + 60, 4);
    if (header_size < table + 40 * count || header_size > image.size())
        throw std::runtime_error("El tamaño de la cabecera PE es inválido.");
    std::vector<Section> sections;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto at = static_cast<std::size_t>(table) + i * 40;
        std::string name(reinterpret_cast<const char*>(image.data() + at), 8);
        name.resize(std::char_traits<char>::length(name.c_str()));
        Section section{name, at, load(image, at + 8, 4), load(image, at + 12, 4),
                        load(image, at + 16, 4), load(image, at + 20, 4), load(image, at + 36, 4)};
        const auto extent = std::max(section.size, section.length);
        if (section.rva < header_size || std::uint64_t(section.rva) + extent > image_size
            || (section.length && (section.offset < header_size
                || std::uint64_t(section.offset) + section.length > image.size())))
            throw std::runtime_error("La distribución de las secciones PE es inválida.");
        for (const auto& existing : sections) {
            if (existing.name == section.name
                || overlaps(section.rva, extent, existing.rva, std::max(existing.size, existing.length))
                || overlaps(section.offset, section.length, existing.offset, existing.length))
                throw std::runtime_error("Las secciones PE se solapan.");
        }
        sections.push_back(std::move(section));
    }
    const auto find_section = [&](const std::string& name) -> const Section& {
        const auto found = std::find_if(sections.begin(), sections.end(),
            [&](const Section& section) { return section.name == name; });
        if (found == sections.end())
            throw std::runtime_error("Falta la sección " + name + ".");
        return *found;
    };

    const auto& text = find_section(".text");
    const auto& rdata = find_section(".rdata");
    if ((text.flags & 0x60000020) != 0x60000020)
        throw std::runtime_error("La sección .text no es ejecutable.");
    const auto branch = require_bytes(image, text, stuck_branch, hex("8b 75 04 e8 45 63 fe ff eb 5f"));
    for (const auto& signature : signatures)
        require_bytes(image, text, signature.address, hex(signature.bytes));
    Bytes slot(4);
    save(slot, 0, is_monster);
    require_bytes(image, rdata, mob_vtable + 4 * 10, slot);
    save(slot, 0, life_state);
    require_bytes(image, rdata, mob_vtable + 4 * 62, slot);

    // Leave a gap after the last instruction and use the trailing mapped padding.
    const auto end = text.offset + text.length;
    auto padding = end;
    while (padding > text.offset && !image[padding - 1])
        --padding;
    const auto code_at = (padding + 31) & ~std::uint32_t(15);
    if (code_at > end)
        throw std::runtime_error("Falta espacio ejecutable para el parche.");
    const auto code_rva = text.rva + code_at - text.offset;
    const auto code = recovery_code(image_base + code_rva);
    if (code.size() > end - code_at)
        throw std::runtime_error("Falta espacio ejecutable para el parche.");
    const auto occupied = static_cast<std::uint32_t>(code_at - text.offset + code.size());
    if (occupied > text.size)
        save(image, text.header + 8, occupied);
    image[branch] = 0xe9;
    save(image, branch + 1, image_base + code_rva - (stuck_branch + 5));
    std::fill_n(image.begin() + branch + 5, 5, std::uint8_t{0x90});
    std::copy(code.begin(), code.end(), image.begin() + code_at);
    update_checksum(image, optional + 64);
}

void run(const Arguments& args)
{
    if (args == Arguments{L"--help"}) {
        report(L"PatchGameServerMobRecovery.exe --input SR_GameServer.exe --output SR_GameServer.mobfix.exe");
        return;
    }
    fs::path input;
    fs::path output;
    if (args.empty()) {
        input = choose_file(L"Seleccionar GameServer legacy", L"Ejecutables", L"*.exe");
        if (input.empty())
            return;
        output = choose_output(L"Guardar copia parcheada", L"SR_GameServer.mobfix.exe", input.parent_path());
        if (output.empty())
            return;
    } else {
        const auto values = options(args, {L"--input", L"--output"});
        input = values[0];
        output = values[1];
    }
    if (CompareStringOrdinal(output.extension().c_str(), -1, L".exe", -1, TRUE) != CSTR_EQUAL)
        throw std::runtime_error("La copia de salida debe terminar en .exe.");
    auto image = read_file(input);
    patch(image);
    write_new_file(output, [&](std::ofstream& file) {
        file.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    });
    show_report(L"Copia parcheada guardada en:\n" + fs::absolute(output).wstring());
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    return run_tool(L"Parche de recuperación de mobs", run);
}
