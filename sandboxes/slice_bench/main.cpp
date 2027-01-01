// Headless slicing benchmark: per-stage wall and CPU time.
// slice_bench <model.{drc,stl}> <scale> <threads> <subdivisions> <copies> <mode> [key=value ...]
//   mode: stages (per-step hook on) | plain (hook off; objects may run concurrently)
#include "libslic3r/libslic3r.h"
#include "libslic3r/Model.hpp"
#include "libslic3r/ModelArrange.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include "libslic3r/Utils.hpp"
#include "libslic3r/Format/DRC.hpp"
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include "result_hash.hpp"
#include <boost/log/core.hpp>
#include <tbb/global_control.h>
#include <sys/resource.h>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <map>
#include <string>
using namespace Slic3r;
static double cpu_now() { rusage r; getrusage(RUSAGE_SELF, &r); return r.ru_utime.tv_sec + r.ru_utime.tv_usec*1e-6 + r.ru_stime.tv_sec + r.ru_stime.tv_usec*1e-6; }
static double wall_now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double W, C, W0, C0;
static void mark(const char *n) {
    double w = wall_now(), c = cpu_now();
    printf("STAGE\t%s\t%.3f\t%.3f\t%.2f\n", n, w - W, c - C, (c - C) / std::max(1e-9, w - W)); fflush(stdout);
    W = w; C = c;
}
// 1:4 midpoint subdivision plus a small radial ripple, a stand-in for sculpted or scanned meshes.
static indexed_triangle_set subdivide(const indexed_triangle_set &in, double amp) {
    indexed_triangle_set out; out.vertices = in.vertices;
    std::map<std::pair<int,int>, int> mid;
    auto m = [&](int a, int b) { auto k = std::minmax(a, b); auto it = mid.find(k); if (it != mid.end()) return it->second;
        Vec3f p = (in.vertices[a] + in.vertices[b]) * 0.5f;
        p += (in.vertices[a].normalized()) * float(amp * std::sin(p.x()*7.1) * std::cos(p.y()*6.3) * std::sin(p.z()*5.7));
        int i = int(out.vertices.size()); out.vertices.push_back(p); mid[k] = i; return i; };
    for (auto &t : in.indices) { int a = m(t[0],t[1]), b = m(t[1],t[2]), c = m(t[2],t[0]);
        out.indices.emplace_back(t[0],a,c); out.indices.emplace_back(a,t[1],b); out.indices.emplace_back(c,b,t[2]); out.indices.emplace_back(a,b,c); }
    return out;
}
int main(int argc, char **argv) {
    if (argc < 7) return 2;
    if (getenv("BENCH_LOG")) set_logging_level(4); else { set_logging_level(0); boost::log::core::get()->set_logging_enabled(false); } set_temporary_dir("/tmp");
    std::string path = argv[1]; double scale = atof(argv[2]); int threads = atoi(argv[3]), sub = atoi(argv[4]), copies = atoi(argv[5]);
    bool stages = std::string(argv[6]) == "stages";
    tbb::global_control gc(tbb::global_control::max_allowed_parallelism, threads);
    TriangleMesh mesh;
    bool ok = path.size() > 4 && path.substr(path.size()-4) == ".drc" ? load_drc(path.c_str(), &mesh) : mesh.ReadSTLFile(path.c_str());
    if (!ok) { fprintf(stderr, "load failed\n"); return 1; }
    mesh.scale(float(scale));
    for (int i = 0; i < sub; ++i) mesh = TriangleMesh(subdivide(mesh.its, 0.03));
    DynamicPrintConfig cfg = DynamicPrintConfig::full_print_config();
    cfg.set_deserialize_strict("printable_area", "0x0,1000x0,1000x1000,0x1000");
    cfg.set_deserialize_strict("printable_height", "1000");
    cfg.set_deserialize_strict("before_layer_change_gcode", "G92 E0");
    for (int i = 7; i < argc; ++i) { std::string s = argv[i]; auto e = s.find('='); cfg.set_deserialize_strict(s.substr(0, e), s.substr(e + 1)); }
    if (stages) {
        cfg.set_key_value("slicing_pipeline_plugin", new ConfigOptionStrings({"bench"}));
        using S = SlicingPipelineStepPlugin;
        Print::set_slicing_pipeline_hook_fn([](Print &, const PrintObject *, S s) {
            const char *n = s == S::posSlice ? "slice" : s == S::posPerimeters ? "perimeters" : s == S::posEstimateCurledExtrusions ? "curled" :
                s == S::posPrepareInfill ? "prepare_infill" : s == S::posInfill ? "infill" : s == S::posIroning ? "ironing" : s == S::posContouring ? "contouring" :
                s == S::posSupportMaterial ? "support" : s == S::posDetectOverhangsForLift ? "overhang_lift" : s == S::posSimplifyPath ? "simplify" :
                s == S::psWipeTower ? "wipe_tower" : s == S::psSkirtBrim ? "skirt_brim" : "other"; mark(n); });
    }
    Model model;
    for (int i = 0; i < copies; ++i) { ModelObject *o = model.add_object(); o->name = "bench" + std::to_string(i);
        TriangleMesh mm = mesh; if (i) mm.scale(float(1.0 + 0.001 * i)); o->add_volume(std::move(mm)); o->add_instance(); }
    arrange_objects(model, InfiniteBed{}, ArrangeParams{scaled(5.)});
    model.center_instances_around_point(Vec2d(500, 500));
    Print print;
    for (ModelObject *mo : model.objects) { mo->ensure_on_bed(); print.auto_assign_extruders(mo); }
    print.apply(model, cfg);
    auto err = print.validate(); if (!err.string.empty()) fprintf(stderr, "validate: %s\n", err.string.c_str());
    print.set_status_silent();
    printf("MODEL\t%s\ttriangles=%zu\tcopies=%d\tthreads=%d\n", path.c_str(), mesh.its.indices.size(), copies, threads);
    W0 = W = wall_now(); C0 = C = cpu_now();
    print.process(); mark(stages ? "process_tail" : "process");
    size_t layers = 0; for (auto *o : print.objects()) layers += o->layers().size();
    GCodeProcessorResult res; std::string out = "/tmp/bench_" + std::to_string(getpid()) + ".gcode";
    print.export_gcode(out, &res, nullptr); mark("gcode_export");
    if (getenv("BENCH_HASH")) print_hash(res);
    rusage r; getrusage(RUSAGE_SELF, &r);
    FILE *f = fopen(out.c_str(), "rb"); long sz = 0; if (f) { fseek(f, 0, SEEK_END); sz = ftell(f); fclose(f); }
    if (!getenv("BENCH_KEEP")) remove(out.c_str()); else printf("GCODE\t%s\n", out.c_str());
    double w = wall_now() - W0, c = cpu_now() - C0;
    printf("TOTAL\t%.3f\t%.3f\t%.2f\tlayers=%zu\tgcode_mb=%.1f\trss_mb=%ld\n", w, c, c / w, layers, sz / 1e6, r.ru_maxrss / 1024);
}
