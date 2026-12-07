// Read the original melee scenario from a map author's SCM or SCX container.
#include <algorithm>
#include <fstream>
#include <iostream>
#include "data_loading.h"

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: extract_chk MAP.scx SCENARIO.chk\n";
        return 2;
    }
    try {
        bwgame::data_loading::mpq_file<> archive(argv[1]);
        bwgame::a_vector<uint8_t> bytes;
        archive(bytes, "staredit\\scenario.chk");
        std::ofstream file;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(argv[2], std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        file.close();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
