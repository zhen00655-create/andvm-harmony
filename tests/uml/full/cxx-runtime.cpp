// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

int main()
{
    std::vector<std::string> words{"delta", "alpha", "beta"};
    std::sort(words.begin(), words.end());
    try {
        std::stoi(words.front());
        return 1;
    } catch (const std::invalid_argument &) {
        std::cout << "HS_CXX_SMOKE " << words[0] << ' ' << words[1] << ' ' << words[2] << " caught\n";
    }
}
