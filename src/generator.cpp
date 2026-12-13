#include "windows.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace {
constexpr std::uint16_t no_cell = 0xffff;
constexpr std::uint32_t no_route = 0xffffffff;

struct Point {
    double x;
    double y;
    double z;
};

class Reader {
public:
    Reader(const Bytes& bytes, std::size_t offset = 0) : data(bytes) { skip(offset); }

    template<class T> T read()
    {
        const auto offset = cursor;
        skip(sizeof(T));
        T value;
        std::memcpy(&value, data.data() + offset, sizeof(T));
        return value;
    }

    std::uint32_t count(std::size_t stride)
    {
        const auto value = read<std::uint32_t>();
        if (value > (data.size() - cursor) / stride)
            throw std::runtime_error("El archivo contiene una sección truncada.");
        return value;
    }

    void skip(std::size_t length)
    {
        if (length > data.size() - cursor)
            throw std::runtime_error("El archivo contiene una sección truncada.");
        cursor += length;
    }

    std::wstring string()
    {
        const auto size = read<std::uint32_t>();
        const auto offset = cursor;
        skip(size);
        std::string name(reinterpret_cast<const char*>(data.data() + offset), size);
        while (!name.empty() && name.back() == '\0')
            name.pop_back();
        return decode_name(name);
    }

    Point point()
    {
        const Point value{read<float>(), read<float>(), read<float>()};
        if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
            throw std::runtime_error("La malla contiene una coordenada inválida.");
        return value;
    }

private:
    const Bytes& data;
    std::size_t cursor = 0;
};

struct Edge {
    std::uint16_t first;
    std::uint16_t second;
    std::uint16_t left;
    std::uint16_t right;
    std::uint8_t flags;
};

struct Mesh {
    std::vector<Point> vertices;
    std::vector<std::array<std::uint16_t, 3>> cells;
    std::vector<Edge> border;
    std::vector<Edge> inside;
};

struct Circle {
    Point center;
    double radius_squared;
};

struct Portal {
    std::uint16_t cell;
    std::uint16_t block;
    std::uint16_t point;
};

struct Block {
    std::wstring resource;
    Point offset{};
    double yaw = 0;
    std::vector<std::uint32_t> adjoining;
    std::vector<Circle> circles;
    std::shared_ptr<const Mesh> mesh;
    std::vector<Point> vertices;
    std::vector<Point> centers;
    std::vector<Point> points;
    std::map<std::uint32_t, Portal> portals;
    std::vector<std::uint32_t> routes;
    std::size_t missing = 0;

    std::uint16_t add_point(const Point& point)
    {
        if (points.size() >= no_cell)
            throw std::runtime_error("El bloque supera el límite de puntos del formato.");
        points.push_back(point);
        return static_cast<std::uint16_t>(points.size() - 1);
    }

    std::size_t size() const { return mesh->cells.size(); }
};

std::wstring lower(std::wstring value)
{
    if (!value.empty())
        CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    return value;
}

fs::path relative_asset(const std::wstring& name)
{
    const fs::path path(name);
    if (path.has_root_path() || std::find(path.begin(), path.end(), fs::path(L"..")) != path.end()
        || name.empty() || name.find(L':') != std::wstring::npos)
        throw std::runtime_error("Ruta de recurso inválida: " + utf8(name));
    return path;
}

using Regions = std::map<std::wstring, std::uint16_t>;

Regions read_regions(const fs::path& data_root)
{
    const auto data = read_file(data_root / L"dungeon" / L"dungeoninfo.txt");
    const std::string contents(data.begin(), data.end());
    std::wistringstream text(decode_name(contents));
    std::wstring line;
    Regions regions;
    std::set<int> assigned;
    while (std::getline(text, line)) {
        if (!line.empty() && line.front() == 0xfeff)
            line.erase(0, 1);
        int enabled = 0, region = 0;
        std::wistringstream fields(line);
        if (!(fields >> enabled >> region) || !(enabled & 255))
            continue;
        const auto first = line.find(L'"');
        const auto last = line.find(L'"', first == std::wstring::npos ? first : first + 1);
        if (first == std::wstring::npos || last == std::wstring::npos || region < 0 || region >= 0x8000)
            throw std::runtime_error("Entrada inválida en dungeoninfo.txt.");
        const auto name = lower(relative_asset(line.substr(first + 1, last - first - 1)).generic_wstring());
        if (!assigned.insert(region).second
            || !regions.emplace(name, static_cast<std::uint16_t>(region | 0x8000)).second)
            throw std::runtime_error("Entrada duplicada en dungeoninfo.txt.");
    }
    return regions;
}

std::uint16_t region_for(const fs::path& dof, const fs::path& root, const Regions& regions)
{
    const auto name = lower(dof.lexically_relative(root).generic_wstring());
    const auto match = regions.find(name);
    if (match != regions.end())
        return match->second;
    auto result = no_cell;
    const auto filename = lower(dof.filename().wstring());
    for (const auto& region : regions) {
        if (fs::path(region.first).filename().wstring() != filename)
            continue;
        if (result != no_cell)
            throw std::runtime_error("El nombre del DOF es ambiguo en dungeoninfo.txt.");
        result = region.second;
    }
    return result;
}

bool header(const Bytes& data, std::string_view name)
{
    return data.size() >= name.size() && std::equal(name.begin(), name.end(), data.begin());
}

std::vector<Block> read_dof(const fs::path& path)
{
    const auto data = read_file(path);
    if (!header(data, "JMXVDOF 0101"))
        throw std::runtime_error("Se espera un archivo JMXVDOF 0101.");
    Reader fields(data, 12);
    const auto block_offset = fields.read<std::uint32_t>();
    const auto linked_offset = fields.read<std::uint32_t>();
    fields.skip(24);
    if (block_offset < 44)
        throw std::runtime_error("La sección de bloques del DOF es inválida.");
    Reader reader(data, block_offset);
    const auto count = reader.count(64);
    if (!count || count >= no_cell)
        throw std::runtime_error("Cantidad de bloques inválida.");
    std::vector<Block> blocks(count);
    for (auto& block : blocks) {
        block.resource = reader.string();
        reader.skip(reader.read<std::uint32_t>());
        reader.skip(4);
        block.offset = reader.point();
        block.yaw = reader.read<float>();
        if (!std::isfinite(block.yaw))
            throw std::runtime_error("Rotación de bloque inválida.");
        reader.skip(48);
        if (reader.read<std::uint8_t>())
            reader.skip(16);
        if (reader.read<std::uint8_t>())
            reader.skip(28);
        reader.skip(reader.read<std::uint32_t>());
        reader.skip(8);
        const auto adjoining = reader.count(4);
        for (std::uint32_t i = 0; i < adjoining; ++i) {
            const auto link = reader.read<std::uint32_t>();
            if (link >= count)
                throw std::runtime_error("Conexión de bloque fuera de rango.");
            block.adjoining.push_back(link);
        }
        reader.skip(4 * reader.count(4));
        const auto objects = reader.count(56);
        const auto circles = reader.read<std::uint32_t>();
        for (std::uint32_t i = 0; i < objects; ++i) {
            reader.skip(reader.read<std::uint32_t>());
            reader.skip(reader.read<std::uint32_t>());
            const auto origin = reader.point();
            reader.skip(24);
            const auto flags = reader.read<std::uint32_t>();
            reader.skip(4);
            const auto radius = reader.read<float>();
            if (flags & 4)
                reader.skip(4);
            if (flags & 2) {
                if (!std::isfinite(radius) || radius < 0)
                    throw std::runtime_error("Radio de colisión inválido.");
                block.circles.push_back({origin, radius});
            }
        }
        if (block.circles.size() != circles)
            throw std::runtime_error("Cantidad de círculos de colisión inválida.");
        const auto decorations = reader.count(64);
        for (std::uint32_t i = 0; i < decorations; ++i) {
            reader.skip(reader.read<std::uint32_t>());
            reader.skip(60);
        }
    }
    if (linked_offset) {
        Reader links(data, linked_offset);
        if (links.read<std::uint32_t>() != count)
            throw std::runtime_error("Lista de bloques enlazados inválida.");
        for (std::uint32_t i = 0; i < count; ++i)
            links.skip(4 * links.count(4));
    }
    return blocks;
}

Mesh read_mesh(const fs::path& root, const std::wstring& resource)
{
    auto path = root / relative_asset(resource);
    auto data = read_file(path);
    std::set<std::wstring> visited{lower(path.wstring())};
    while (!header(data, "JMXVBMS 0110")) {
        std::size_t field = 0;
        if (header(data, "JMXVRES 0109"))
            field = 40;
        else if (header(data, "JMXVCPD 0101"))
            field = 12;
        else
            throw std::runtime_error("Formato de malla incompatible: " + utf8(path.filename().wstring()));
        const auto offset = Reader(data, field).read<std::uint32_t>();
        if (!offset)
            throw std::runtime_error("El recurso no referencia una malla.");
        path = root / relative_asset(Reader(data, offset).string());
        if (!visited.insert(lower(path.wstring())).second)
            throw std::runtime_error("Referencia circular entre mallas.");
        data = read_file(path);
    }

    const auto offset = Reader(data, 40).read<std::uint32_t>();
    const auto flags = Reader(data, 56).read<std::uint32_t>();
    if (!offset)
        throw std::runtime_error("El archivo BMS carece de malla de navegación.");
    Reader reader(data, offset);
    Mesh mesh;
    const auto vertices = reader.count(13);
    if (!vertices || vertices > std::uint32_t(no_cell) + 1)
        throw std::runtime_error("Cantidad de vértices inválida.");
    for (std::uint32_t i = 0; i < vertices; ++i) {
        mesh.vertices.push_back(reader.point());
        reader.skip(1);
    }
    const auto cells = reader.count(8 + ((flags & 2) != 0));
    if (!cells || cells >= no_cell)
        throw std::runtime_error("Cantidad de celdas inválida.");
    for (std::uint32_t i = 0; i < cells; ++i) {
        const std::array<std::uint16_t, 3> corners{
            reader.read<std::uint16_t>(), reader.read<std::uint16_t>(), reader.read<std::uint16_t>()};
        if (*std::max_element(corners.begin(), corners.end()) >= vertices)
            throw std::runtime_error("Vértice de celda fuera de rango.");
        mesh.cells.push_back(corners);
        reader.skip(2 + ((flags & 2) != 0));
    }
    for (auto* edges : {&mesh.border, &mesh.inside}) {
        const auto count = reader.count(9 + ((flags & 1) != 0));
        for (std::uint32_t i = 0; i < count; ++i) {
            const Edge edge{reader.read<std::uint16_t>(), reader.read<std::uint16_t>(),
                            reader.read<std::uint16_t>(), reader.read<std::uint16_t>(),
                            reader.read<std::uint8_t>()};
            if (edge.first >= vertices || edge.second >= vertices || edge.left >= cells
                || (edge.right != no_cell && edge.right >= cells))
                throw std::runtime_error("Arista fuera de rango.");
            for (const auto cell : {edge.left, edge.right}) {
                if (cell == no_cell)
                    continue;
                const auto& corners = mesh.cells[cell];
                if (std::find(corners.begin(), corners.end(), edge.first) == corners.end()
                    || std::find(corners.begin(), corners.end(), edge.second) == corners.end())
                    throw std::runtime_error("La arista no pertenece a su celda.");
            }
            edges->push_back(edge);
            if (flags & 1)
                reader.skip(1);
        }
    }
    return mesh;
}

Point blend(const Point& a, const Point& b, double weight)
{
    return {a.x + weight * (b.x - a.x), a.y + weight * (b.y - a.y), a.z + weight * (b.z - a.z)};
}

double distance_xz(const Point& a, const Point& b)
{
    return std::hypot(a.x - b.x, a.z - b.z);
}

double distance_3d(const Point& a, const Point& b)
{
    return std::hypot(std::hypot(a.x - b.x, a.y - b.y), a.z - b.z);
}

bool hits_circle(const Circle& circle, const Point& start, const Point& end)
{
    const auto dx = end.x - start.x;
    const auto dz = end.z - start.z;
    const auto squared = dx * dx + dz * dz;
    const auto ratio = squared == 0 ? 0.0 :
        std::clamp(((circle.center.x - start.x) * dx + (circle.center.z - start.z) * dz) / squared,
                   0.0, 1.0);
    const auto distance = distance_xz(circle.center, blend(start, end, ratio));
    return distance * distance <= circle.radius_squared;
}

bool crosses_edge(const Point& start, const Point& end, const Point& first, const Point& second)
{
    const auto dx = end.x - start.x;
    const auto dz = end.z - start.z;
    const auto ex = second.x - first.x;
    const auto ez = second.z - first.z;
    const auto px = first.x - start.x;
    const auto pz = first.z - start.z;
    const auto denominator = dx * ez - dz * ex;
    if (std::abs(denominator) < 1e-9)
        return false;
    const auto move = (px * ez - pz * ex) / denominator;
    const auto edge = (px * dz - pz * dx) / denominator;
    return move > 0 && move < 1 && edge > 0 && edge < 1;
}

bool inside_cell(const Block& block, std::uint16_t cell, const Point& point)
{
    const auto& corners = block.mesh->cells[cell];
    double min_side = 0;
    double max_side = 0;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto& first = block.vertices[corners[i]];
        const auto& second = block.vertices[corners[(i + 1) % corners.size()]];
        const auto side = (second.x - first.x) * (point.z - first.z)
                        - (second.z - first.z) * (point.x - first.x);
        min_side = std::min(min_side, side);
        max_side = std::max(max_side, side);
    }
    return min_side == 0 || max_side == 0;
}

bool dungeon_step_reaches(const Point& start, const Point& point, const Point& first, const Point& second,
                         const Block& target, std::uint16_t cell)
{
    const Point stored{static_cast<float>(point.x), static_cast<float>(point.y), static_cast<float>(point.z)};
    const auto length = distance_xz(start, stored);
    if (!length)
        return false;
    // The server extends very short moves, encodes the target as integers and stops within 0.5.
    auto end = blend(start, stored, std::max(1.0, 5.0 / length));
    end.x = std::trunc(end.x);
    end.z = std::trunc(end.z);
    const auto travel = distance_xz(start, end);
    if (travel <= 0.5 || !inside_cell(target, cell, end))
        return false;
    const auto arrival = blend(start, end, 1.0 - 0.5 / travel);
    return crosses_edge(start, arrival, first, second) && inside_cell(target, cell, arrival);
}

std::optional<Point> waypoint(const Block& from, std::uint16_t source, const Edge& exit,
                              const Block& to, std::uint16_t target, const Edge& entry)
{
    const auto& start = from.centers[source];
    const auto& destination = to.centers[target];
    const auto& first = to.vertices[entry.first];
    const auto& second = to.vertices[entry.second];
    const auto& source_first = from.vertices[exit.first];
    const auto& source_second = from.vertices[exit.second];
    const auto source_middle = blend(source_first, source_second, 0.5);
    const auto target_middle = blend(first, second, 0.5);
    constexpr double normal_inset = 12.0;
    // A point deeper inside a skewed triangle can steer the approach past its shared edge.
    for (const double inset : {normal_inset, 6.0, 3.0, 2.0, 1.0, 0.5}) {
        std::optional<Point> best;
        double score = std::numeric_limits<double>::infinity();
        for (const double fraction : {0.5, 0.3, 0.7, 0.2, 0.8}) {
            const auto crossing = blend(first, second, fraction);
            const auto distance = distance_xz(crossing, destination);
            const auto point = blend(crossing, destination, distance ? std::min(0.40, inset / distance) : 0.40);
            if (!crosses_edge(start, point, source_first, source_second))
                continue;
            if (inset != normal_inset
                && !dungeon_step_reaches(start, point, source_first, source_second, to, target))
                continue;
            const auto blocked = [&](const Circle& circle) { return hits_circle(circle, start, point); };
            if (std::any_of(from.circles.begin(), from.circles.end(), blocked)
                || std::any_of(to.circles.begin(), to.circles.end(), blocked))
                continue;
            const auto value = distance_xz(point, target_middle) + distance_xz(point, source_middle);
            if (value < score) {
                score = value;
                best = point;
            }
        }
        if (best)
            return best;
    }
    return std::nullopt;
}

void intra_routes(Block& block)
{
    const auto count = block.size();
    using Step = std::pair<std::uint16_t, std::uint16_t>;
    std::vector<std::vector<std::uint16_t>> incoming(count);
    std::vector<std::vector<Step>> outgoing(count);
    const auto add_step = [&](const Edge& edge, std::uint16_t from, std::uint16_t to, unsigned mask) {
        if (edge.flags & mask)
            return;
        if (const auto point = waypoint(block, from, edge, block, to, edge)) {
            incoming[to].push_back(from);
            outgoing[from].emplace_back(to, block.add_point(*point));
        }
    };
    for (const auto& edge : block.mesh->inside) {
        if ((edge.flags & 4) && edge.right != no_cell) {
            add_step(edge, edge.left, edge.right, 2);
            add_step(edge, edge.right, edge.left, 1);
        }
    }
    block.routes.assign(count * count, no_route);
    // Search backwards from each destination so each chosen step makes progress.
    std::vector<int> distance(count);
    std::vector<std::uint16_t> frontier;
    frontier.reserve(count);
    for (std::size_t to = 0; to < count; ++to) {
        std::fill(distance.begin(), distance.end(), -1);
        distance[to] = 0;
        frontier.clear();
        frontier.push_back(static_cast<std::uint16_t>(to));
        for (std::size_t i = 0; i < frontier.size(); ++i) {
            const auto cell = frontier[i];
            for (const auto adjacent : incoming[cell]) {
                if (distance[adjacent] == -1) {
                    distance[adjacent] = distance[cell] + 1;
                    frontier.push_back(adjacent);
                }
            }
        }

        const auto row = to * count;
        block.routes[row + to] = 0;
        block.missing += count - frontier.size();
        for (const auto from : frontier) {
            const auto hops = distance[from];
            if (hops == 0)
                continue;
            const auto missing = std::make_pair(std::numeric_limits<int>::max(), no_cell);
            auto first = missing;
            auto second = missing;
            for (const auto& step : outgoing[from]) {
                const auto next = distance[step.first];
                if (next < 0 || next >= hops)
                    continue;
                const auto candidate = std::make_pair(next, step.second);
                if (candidate < first) {
                    second = first;
                    first = candidate;
                } else if (candidate < second) {
                    second = candidate;
                }
            }
            if (second == missing)
                second = first;
            block.routes[row + from] = (std::uint32_t(first.second) << 16) | second.second;
        }
    }
}

bool same_edge(const Block& left, const Edge& exit, const Block& right, const Edge& entry)
{
    const auto& a = left.vertices[exit.first];
    const auto& b = left.vertices[exit.second];
    const auto& c = right.vertices[entry.first];
    const auto& d = right.vertices[entry.second];
    if (distance_3d(a, c) < 5)
        return distance_3d(b, d) < 5;
    return distance_3d(a, d) < 5 && distance_3d(b, c) < 5;
}

struct BoundaryLink {
    std::uint16_t block;
    std::uint16_t edge;
    std::uint16_t arrival;
};

std::vector<std::uint16_t> inter_routes(std::vector<Block>& blocks, std::size_t& missing)
{
    const auto count = blocks.size();
    std::vector<std::vector<std::uint16_t>> boundary(count);
    std::vector<std::vector<BoundaryLink>> incoming(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& edges = blocks[i].mesh->border;
        for (std::size_t n = 0; n < edges.size(); ++n) {
            if (!(edges[n].flags & 8))
                continue;
            if (n >= no_cell)
                throw std::runtime_error("El identificador de una arista de portal excede el formato.");
            boundary[i].push_back(static_cast<std::uint16_t>(n));
        }
    }
    for (std::size_t source = 0; source < count; ++source) {
        auto& block = blocks[source];
        for (const auto id : boundary[source]) {
            const auto& exit = block.mesh->border[id];
            const Edge* entry = nullptr;
            std::uint32_t next = 0;
            for (const auto candidate : block.adjoining) {
                const auto& target = blocks[candidate];
                for (const auto other : boundary[candidate]) {
                    const auto& edge = target.mesh->border[other];
                    if (same_edge(block, exit, target, edge)) {
                        entry = &edge;
                        next = candidate;
                        break;
                    }
                }
                if (entry)
                    break;
            }
            if (entry) {
                auto& target = blocks[next];
                if (const auto point = waypoint(block, exit.left, exit, target, entry->left, *entry)) {
                    block.portals[id] = {exit.left, static_cast<std::uint16_t>(next), target.add_point(*point)};
                    incoming[next].push_back({static_cast<std::uint16_t>(source), id, entry->left});
                    continue;
                }
            }
            ++missing;
        }
    }

    std::vector<std::uint16_t> routes(count * count, no_cell);
    for (std::size_t destination = 0; destination < count; ++destination) {
        const auto row = destination * count;
        std::deque<std::size_t> queue{destination};
        while (!queue.empty()) {
            const auto direct = queue.front();
            queue.pop_front();
            for (const auto& link : incoming[direct]) {
                if (link.block == destination || routes[row + link.block] != no_cell)
                    continue;
                if (direct != destination) {
                    const auto& block = blocks[direct];
                    const auto exit = block.portals.at(routes[row + direct]).cell;
                    if (block.routes[exit * block.size() + link.arrival] == no_route)
                        continue;
                }
                routes[row + link.block] = link.edge;
                queue.push_back(link.block);
            }
        }
    }
    return routes;
}

template<class T> void write_value(std::ofstream& file, T value)
{
    file.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

template<class T> void write_array(std::ofstream& file, const std::vector<T>& values)
{
    file.write(reinterpret_cast<const char*>(values.data()),
               static_cast<std::streamsize>(values.size() * sizeof(T)));
}

void write_dat(const fs::path& output, std::uint16_t region, const std::vector<Block>& blocks,
               const std::vector<std::uint16_t>& fastest)
{
    write_new_file(output, [&](std::ofstream& file) {
        write_value<std::uint8_t>(file, 1);
        write_value<std::uint32_t>(file, 0);
        write_value(file, region);
        write_value(file, static_cast<std::uint32_t>(blocks.size()));
        for (std::size_t i = 0; i < blocks.size(); ++i) {
            const auto& block = blocks[i];
            write_value(file, static_cast<std::uint32_t>(i));
            write_value(file, static_cast<std::uint32_t>(block.size()));
            write_value(file, static_cast<std::uint32_t>(block.points.size()));
            write_array(file, block.routes);
            write_value(file, static_cast<std::uint32_t>(block.portals.size()));
            for (const auto& portal : block.portals) {
                write_value(file, portal.first);
                write_value(file, portal.second.cell);
                write_value(file, portal.second.block);
                write_value(file, portal.second.point);
            }
        }
        write_array(file, fastest);
        write_value<std::uint32_t>(file, 0);
        const auto offset = file.tellp();
        write_value(file, region);
        write_value(file, static_cast<std::uint32_t>(blocks.size()));
        for (const auto& block : blocks) {
            write_value(file, static_cast<std::uint32_t>(block.points.size()));
            for (const auto& point : block.points) {
                write_value(file, static_cast<float>(point.x));
                write_value(file, static_cast<float>(point.y));
                write_value(file, static_cast<float>(point.z));
            }
        }
        write_value<std::uint32_t>(file, 0);
        if (file.tellp() > std::numeric_limits<std::int32_t>::max())
            throw std::runtime_error("El archivo excede el tamaño admitido.");
        file.seekp(1);
        write_value(file, static_cast<std::uint32_t>(offset));
    });
}

std::wstring generate_one(const fs::path& data, const fs::path& dof, const fs::path& output,
                          std::uint16_t region)
{
    auto blocks = read_dof(dof);
    std::map<std::wstring, std::shared_ptr<const Mesh>> meshes;
    std::uint64_t matrix_bytes = 2ULL * blocks.size() * blocks.size();
    for (auto& block : blocks) {
        auto& mesh = meshes[lower(block.resource)];
        if (!mesh)
            mesh = std::make_shared<Mesh>(read_mesh(data, block.resource));
        block.mesh = mesh;
        const auto cosine = std::cos(block.yaw);
        const auto sine = std::sin(block.yaw);
        for (const auto& vertex : mesh->vertices)
            block.vertices.push_back({cosine * vertex.x - sine * vertex.z + block.offset.x,
                                      vertex.y + block.offset.y,
                                      sine * vertex.x + cosine * vertex.z + block.offset.z});
        for (const auto& cell : mesh->cells) {
            const auto& a = block.vertices[cell[0]];
            const auto& b = block.vertices[cell[1]];
            const auto& c = block.vertices[cell[2]];
            block.centers.push_back({(a.x + b.x + c.x) / 3.0, (a.y + b.y + c.y) / 3.0,
                                     (a.z + b.z + c.z) / 3.0});
        }
        matrix_bytes += 4ULL * block.size() * block.size();
    }
    if (matrix_bytes >= std::numeric_limits<std::int32_t>::max())
        throw std::runtime_error("Las matrices exceden el tamaño de archivo admitido.");
    for (auto& block : blocks)
        intra_routes(block);
    std::size_t missing_portals = 0;
    const auto fastest = inter_routes(blocks, missing_portals);
    const auto target = output / (L"AINavData_" + std::to_wstring(region) + L".dat");
    write_dat(target, region, blocks, fastest);

    std::size_t cells = 0, portals = 0, missing = 0;
    for (const auto& block : blocks) {
        cells += block.size();
        portals += block.portals.size();
        missing += block.missing;
    }
    return target.filename().wstring() + L" · " + std::to_wstring(blocks.size()) + L" bloques, "
        + std::to_wstring(cells) + L" celdas, " + std::to_wstring(portals) + L" portales. "
        + std::to_wstring(missing) + L" pares sin ruta y " + std::to_wstring(missing_portals)
        + L" portales sin conexión transitable.";
}

bool same_path(const fs::path& a, const fs::path& b)
{
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

void run(const Arguments& args)
{
    if (args == Arguments{L"--help"}) {
        report(L"AINavDataGenerator.exe --data Data --input dungeon.dof --output Salida");
        return;
    }
    fs::path data, input, output;
    if (args.empty()) {
        data = choose_folder(L"Seleccionar la carpeta Data extraída del GameServer");
        if (data.empty())
            return;
        const auto mode = MessageBoxW(nullptr, L"Sí: seleccionar un archivo DOF.\n"
            L"No: seleccionar una carpeta con archivos DOF.", L"Origen de los DOF",
            MB_YESNOCANCEL | MB_ICONQUESTION);
        if (mode == IDCANCEL)
            return;
        input = mode == IDYES ? choose_file(L"Seleccionar DOF", L"Dungeon", L"*.dof") :
                                choose_folder(L"Seleccionar carpeta con archivos DOF");
        if (input.empty())
            return;
        output = choose_folder(L"Seleccionar carpeta de salida");
        if (output.empty())
            return;
    } else {
        const auto parsed = options(args, {L"--data", L"--input", L"--output"});
        data = parsed[0];
        input = parsed[1];
        output = parsed[2];
    }
    data = fs::weakly_canonical(data);
    input = fs::weakly_canonical(input);
    output = fs::weakly_canonical(output);
    if (same_path(output, data / L"navmesh"))
        throw std::runtime_error("Elige una carpeta de salida aparte de Data\\navmesh.");
    const auto regions = read_regions(data);
    const bool batch = fs::is_directory(input);
    std::vector<fs::path> files;
    const auto is_dof = [](const fs::path& filename) { return lower(filename.extension().wstring()) == L".dof"; };
    if (batch) {
        for (const auto& entry : fs::recursive_directory_iterator(input)) {
            if (entry.is_regular_file() && is_dof(entry.path()))
                files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());
    } else if (is_dof(input) && fs::is_regular_file(input)) {
        files.push_back(input);
    }
    if (files.empty())
        throw std::runtime_error("No se encontraron archivos DOF.");
    fs::create_directories(output);

    std::set<std::uint16_t> generated;
    std::size_t failed = 0, skipped = 0;
    std::wstring details;
    const auto record = [&](const std::wstring& message) {
        if (!args.empty())
            report(message);
        else if (details.size() < 2400)
            details += message + L"\n";
    };
    for (const auto& file : files) {
        try {
            const auto region = region_for(file, data, regions);
            if (region == no_cell) {
                if (!batch)
                    throw std::runtime_error("El DOF no figura en dungeoninfo.txt.");
                ++skipped;
                record(L"Omitido: " + file.filename().wstring() + L" (sin región habilitada).");
                continue;
            }
            if (generated.count(region))
                throw std::runtime_error("La región ya se generó con otro DOF.");
            record(generate_one(data, file, output, region));
            generated.insert(region);
        } catch (const std::exception& error) {
            if (!batch)
                throw;
            ++failed;
            record(file.filename().wstring() + L": " + decode_name(error.what()));
        }
    }
    const auto summary = L"Generados: " + std::to_wstring(generated.size()) + L" · Errores: "
        + std::to_wstring(failed) + L" · Omitidos: " + std::to_wstring(skipped);
    if (!generated.size() || failed)
        throw std::runtime_error(utf8(summary + (details.empty() ? L"" : L"\n\n" + details)));
    show_report(summary + (details.empty() ? L"" : L"\n\n" + details)
                + L"\nSalida: " + output.wstring());
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    return run_tool(L"Generador de AINavData", run);
}
