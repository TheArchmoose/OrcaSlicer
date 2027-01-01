// time_gcode <lines per buffer, 0 to load the file> <repeat> <gcode> [key=value ...]: estimates a G-code file and prints the hash of the result.
#include "result_hash.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Utils.hpp"
#include <boost/log/core.hpp>
#include <chrono>
#include <fstream>
using namespace Slic3r;
int main(int argc, char **argv) {
    set_logging_level(0); boost::log::core::get()->set_logging_enabled(false); set_temporary_dir("/tmp");
    const int lines = atoi(argv[1]);
    for (int n = atoi(argv[2]); n > 0; --n) {
        GCodeProcessor p;
        auto start = std::chrono::steady_clock::now();
        if (lines == 0) {
            p.process_file(argv[3]);
        } else {
            DynamicPrintConfig cfg = DynamicPrintConfig::full_print_config();
            for (int i = 4; i < argc; ++i) { std::string s = argv[i]; auto e = s.find('='); cfg.set_deserialize_strict(s.substr(0, e), s.substr(e + 1)); }
            PrintConfig pc; pc.apply(cfg, true);
            p.apply_config(pc);
            p.initialize_result_moves();
            std::ifstream f(argv[3]); std::string l, b; int c = 0;
            while (std::getline(f, l)) { b += l + "\n"; if (++c == lines) { p.process_buffer(b); b.clear(); c = 0; } }
            p.process_buffer(b);
            p.finalize(false);
        }
        printf("SECONDS\t%.3f\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        if (n == 1) print_hash(p.get_result());
    }
}
