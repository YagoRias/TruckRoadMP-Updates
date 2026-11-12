#include "sii_repair.hpp"

#include <cctype>
#include <sstream>
#include <vector>

namespace TruckRoad {

namespace {

std::string TrimSii(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return std::string();
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

// Replaces the numeric value of a SII line with 0. Returns true when a number was replaced.
bool ZeroSiiNumericValue(std::string& line) {
    size_t sep = line.find(':');
    size_t value_start = (sep == std::string::npos) ? std::string::npos : sep + 1;
    if (value_start == std::string::npos) {
        size_t sp = line.find_first_of(" \t");
        if (sp == std::string::npos) return false;
        value_start = sp + 1;
    }

    size_t i = value_start;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
    size_t number_start = i;
    if (i < line.size() && (line[i] == '-' || line[i] == '+')) i++;
    bool has_digits = false;
    while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i]))) { i++; has_digits = true; }
    if (i < line.size() && line[i] == '.') {
        i++;
        while (i < line.size() && std::isdigit(static_cast<unsigned char>(line[i]))) { i++; has_digits = true; }
    }
    if (!has_digits) return false;

    line.replace(number_start, i - number_start, "0");
    return true;
}

} // namespace

int ZeroVehicleWearInSii(std::string& content) {
    enum class BlockKind { Other, Truck, Trailer, Wear };

    std::vector<std::string> lines;
    {
        std::istringstream in(content);
        std::string line;
        while (std::getline(in, line)) lines.push_back(line);
    }

    std::vector<BlockKind> stack;
    int changed = 0;

    for (std::string& line : lines) {
        std::string trimmed = TrimSii(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;

        BlockKind current = stack.empty() ? BlockKind::Other : stack.back();

        size_t brace = trimmed.find('{');
        if (brace != std::string::npos) {
            // Block opener: "<name> {" or "<name>: <type> {"
            std::string head = TrimSii(trimmed.substr(0, brace));
            size_t colon = head.find(':');
            std::string key = TrimSii(colon == std::string::npos ? head : head.substr(0, colon));
            size_t dot = key.find_last_of('.');
            if (dot != std::string::npos) key = TrimSii(key.substr(dot + 1));

            BlockKind kind = BlockKind::Other;
            if (key == "truck") {
                kind = BlockKind::Truck;
            } else if (key == "trailer") {
                kind = BlockKind::Trailer;
            } else if ((key == "wear" || key == "damage") &&
                       (current == BlockKind::Truck || current == BlockKind::Trailer)) {
                kind = BlockKind::Wear;
            }
            stack.push_back(kind);
        } else {
            // Value line: "name: value" or "name value"
            std::string key = trimmed;
            size_t colon = trimmed.find(':');
            if (colon != std::string::npos) {
                key = TrimSii(trimmed.substr(0, colon));
            } else {
                size_t sp = trimmed.find_first_of(" \t");
                key = (sp == std::string::npos) ? trimmed : TrimSii(trimmed.substr(0, sp));
            }

            const bool is_wear_value =
                (current == BlockKind::Wear) ||
                ((current == BlockKind::Truck || current == BlockKind::Trailer) &&
                 (key == "wear" || key == "damage"));
            if (is_wear_value && ZeroSiiNumericValue(line)) {
                changed++;
            }
        }

        // Close every block that ends on this line.
        for (size_t c = trimmed.find('}'); c != std::string::npos; c = trimmed.find('}', c + 1)) {
            if (!stack.empty()) stack.pop_back();
        }
    }

    if (changed > 0) {
        std::string rebuilt;
        rebuilt.reserve(content.size());
        for (const std::string& line : lines) {
            rebuilt += line;
            rebuilt += '\n';
        }
        content.swap(rebuilt);
    }
    return changed;
}

} // namespace TruckRoad
