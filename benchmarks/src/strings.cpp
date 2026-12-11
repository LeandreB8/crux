#include <cstdint>
#include <iostream>
#include <string>

int main() {
    int64_t total = 0;
    for (int32_t i = 0; i < 50000; i++) {
        std::string line = "  12,34,56,78,90  ";
        size_t s = line.find_first_not_of(' ');
        size_t e = line.find_last_not_of(' ');
        std::string clean = line.substr(s, e - s + 1);
        size_t pos = 0;
        while (pos <= clean.size()) {
            size_t comma = clean.find(',', pos);
            std::string part = (comma == std::string::npos) ? clean.substr(pos) : clean.substr(pos, comma - pos);
            total += std::stoi(part);
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    std::cout << total << "\n";
    return 0;
}
