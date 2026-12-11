#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

int main() {
    int64_t total = 0;
    for (int32_t it = 0; it < 30000; it++) {
        std::vector<int32_t> tmp;
        for (int32_t j = 0; j < 64; j++) {
            tmp.push_back(it + j);
        }
        std::string tag = "iter=" + std::to_string(it) + ":last=" + std::to_string(tmp[63]);
        total += static_cast<int64_t>(tmp[0]) + static_cast<int64_t>(tmp[63]) + static_cast<int64_t>(tag.size());
    }
    std::cout << total << "\n";
    return 0;
}
