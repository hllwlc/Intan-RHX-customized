#include "channel_map.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <vector>

namespace app {

namespace {
std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}
std::string upper(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
bool number(const std::string& s, double& v) {
    if (s.empty()) return false;
    char* end = nullptr;
    v = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size() && std::isfinite(v);
}
// 支持双引号包裹的字段（内含逗号或换行）。
std::vector<std::vector<std::string>> rows_of(const std::string& t) {
    std::vector<std::vector<std::string>> rows(1);
    std::string cell;
    bool quoted = false;
    auto end_cell = [&] { rows.back().push_back(trim(cell)); cell.clear(); };
    for (size_t i = 0; i < t.size(); ++i) {
        const char c = t[i];
        if (quoted) {
            if (c == '"' && i + 1 < t.size() && t[i + 1] == '"') { cell += '"'; ++i; }
            else if (c == '"') quoted = false;
            else cell += c;
        } else if (c == '"') quoted = true;
        else if (c == ',') end_cell();
        else if (c == '\n') { end_cell(); rows.emplace_back(); }
        else cell += c;
    }
    end_cell();
    return rows;
}
}  // namespace

bool ChannelMap::parse(const std::string& csv, std::string& err) {
    const std::string body = csv.compare(0, 3, "\xEF\xBB\xBF") == 0 ? csv.substr(3) : csv;
    const auto rows = rows_of(body);
    int cn = -1, cx = -1, cy = -1, cz = -1, cs = -1;
    for (int i = 0; i < static_cast<int>(rows[0].size()); ++i) {
        const std::string h = rows[0][i];
        if (h == "原生通道名" || upper(h) == "NATIVE_NAME") cn = i;
        else if (upper(h) == "X" || upper(h) == "X_UM") cx = i;
        else if (upper(h) == "Y" || upper(h) == "Y_UM") cy = i;
        else if (upper(h) == "Z" || upper(h) == "Z_UM" || h == "深度") cz = i;
        else if (upper(h) == "SHANK" || h == "丝" || h == "杆") cs = i;
    }
    if (cn < 0 || cx < 0 || cy < 0) { err = "表头缺少「原生通道名」「x」「y」中的某一列"; return false; }
    std::map<std::string, ChannelPos> out;
    for (size_t r = 1; r < rows.size(); ++r) {
        const auto& row = rows[r];
        if (std::all_of(row.begin(), row.end(), [](const std::string& s) { return s.empty(); })) continue;
        const std::string line = "第 " + std::to_string(r + 1) + " 行";
        if (static_cast<int>(row.size()) <= std::max({cn, cx, cy})) { err = line + "列数不够"; return false; }
        const std::string name = upper(row[cn]);
        ChannelPos p;
        if (name.empty()) { err = line + "没有通道名"; return false; }
        if (!number(row[cx], p.x) || !number(row[cy], p.y)) { err = line + "坐标不是数字"; return false; }
        if (cz >= 0 && (cz >= static_cast<int>(row.size()) || !number(row[cz], p.z))) { err = line + "深度不是数字"; return false; }
        if (cs >= 0 && cs < static_cast<int>(row.size())) p.shank = row[cs];
        if (!out.emplace(name, p).second) { err = line + "通道 " + name + " 重复"; return false; }
    }
    if (out.empty()) { err = "表里没有任何通道"; return false; }
    pos_ = std::move(out);
    deep_ = cz >= 0;
    return true;
}

const ChannelPos* ChannelMap::find(const std::string& name) const {
    const auto it = pos_.find(upper(name));
    return it == pos_.end() ? nullptr : &it->second;
}

PortLayout port_layout(const std::vector<std::string>& names) {
    PortLayout out;
    out.pos.resize(names.size());
    std::map<std::string, std::vector<size_t>> ports;
    for (size_t i = 0; i < names.size(); ++i) ports[names[i].substr(0, names[i].find('-'))].push_back(i);
    size_t largest = 0;
    for (const auto& g : ports) largest = std::max(largest, g.second.size());
    const size_t cols = largest <= 32 ? 8 : 16, rows = (largest + cols - 1) / cols;
    const size_t per_row = std::clamp<size_t>(ports.size(), 1, 4);
    size_t k = 0;
    for (const auto& g : ports) {
        const double x0 = static_cast<double>(k % per_row) * (cols + 1.6), y0 = static_cast<double>(k / per_row) * (rows + 1.8);
        out.boards.push_back({g.first, x0 - 0.8, y0 - 0.8, cols + 0.6, rows + 0.6});
        for (size_t i = 0; i < g.second.size(); ++i)
            out.pos[g.second[i]] = {x0 + static_cast<double>(i % cols), y0 + static_cast<double>(i / cols)};
        ++k;
    }
    return out;
}

}  // namespace app
