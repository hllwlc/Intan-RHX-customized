// 电极构型表：原生通道名 -> 平面坐标（µm）。CSV 与 Python 版 docs/channel-mapping.md 兼容，
// 用「原生通道名 / x / y」三列；另认两个可选列：「z」（或「深度」，µm，向下为正）和「shank」（或「丝」「杆」，属于哪一根）。
// 有深度时，总览按真实立体结构画，同一丝号的触点连成一根。其余列忽略。
#ifndef APP_CHANNEL_MAP_H
#define APP_CHANNEL_MAP_H

#include <map>
#include <string>
#include <vector>

namespace app {

struct ChannelPos { double x = 0.0, y = 0.0, z = 0.0; std::string shank; };  // z：入组织深度（µm，向下为正）

class ChannelMap {
public:
    // 解析整张表；任何一行有问题都整体拒绝并在 err 里写明行号，原表保持不变。
    bool parse(const std::string& csv, std::string& err);
    void clear() { pos_.clear(); deep_ = false; }
    bool empty() const { return pos_.empty(); }
    size_t size() const { return pos_.size(); }
    bool deep() const { return deep_; }  // 给了深度
    const ChannelPos* find(const std::string& name) const;

private:
    std::map<std::string, ChannelPos> pos_;  // 键为大写原生名
    bool deep_ = false;
};

// 没有构型表时的排法：每个端口一块板，板内每行 8 或 16 个，一行最多四块板。y 向下。
struct PortLayout {
    struct Board { std::string name; double x, y, w, h; };
    std::vector<ChannelPos> pos;  // 与通道同序
    std::vector<Board> boards;
};
PortLayout port_layout(const std::vector<std::string>& names);

}  // namespace app

#endif  // APP_CHANNEL_MAP_H
