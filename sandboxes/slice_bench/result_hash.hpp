#pragma once
#include "libslic3r/GCode/GCodeProcessor.hpp"
#include <cstdio>
#include <cstring>
#include <map>
// Prints a hash over everything that the time estimate leaves in the result.
struct Hash { uint64_t h = 1469598103934665603ull;
    template<class T> void add(const T &v) { static_assert(std::is_arithmetic_v<T> || std::is_enum_v<T>); unsigned char b[sizeof(T)]; memcpy(b, &v, sizeof(T)); for (auto c : b) h = (h ^ c) * 1099511628211ull; } };
inline void print_hash(const Slic3r::GCodeProcessorResult &r) {
    Hash m, t, o, s;
    for (const auto &v : r.moves) {
        m.add(v.gcode_id); m.add(v.type); m.add(v.extrusion_role); m.add(v.extruder_id); m.add(v.cp_color_id); for (int i = 0; i < 3; ++i) m.add(v.position[i]);
        m.add(v.delta_extruder); m.add(v.feedrate); m.add(v.width); m.add(v.height); m.add(v.mm3_per_mm); m.add(v.travel_dist); m.add(v.fan_speed); m.add(v.temperature);
        m.add(v.pressure_advance); m.add(v.acceleration); m.add(v.jerk); m.add(v.layer_duration); m.add(v.layer_id); m.add(v.internal_only); m.add(v.object_label_id); m.add(v.print_z);
        m.add(v.overhang_percentage); m.add(v.overhang_width_ratio); m.add(v.overhang_profile_id);
        t.add(v.actual_feedrate); t.add(v.time[0]); t.add(v.time[1]); }
    for (const auto &p : r.overhang_line_profiles) for (int i = 0; i < 3; ++i) { o.add(p.start[i]); o.add(p.end[i]); }
    const auto mass = [&o](const auto &b) { for (const auto &x : b.printed_up_to_layer) { o.add(x.mass); for (int i = 0; i < 3; ++i) o.add(x.moment[i]); } };
    mass(r.plate_mass); for (auto &x : r.object_masses) mass(x); for (auto &x : r.body_masses) mass(x); for (auto &x : r.support_masses) mass(x);
    for (const auto &i : r.custom_gcode_per_print_z) o.add(i.print_z);
    o.add(r.exclusion_volume_conflict_move_id); o.add(r.exclusion_volume_conflict_gcode_id);
    const auto &p = r.print_statistics;
    for (const auto &d : p.modes) { s.add(d.time); s.add(d.prepare_time); for (const auto &c : d.custom_gcode_times) { s.add(c.first); s.add(c.second.first); s.add(c.second.second); } }
    for (auto *mp : {&p.model_volumes_per_extruder, &p.support_volumes_per_extruder, &p.total_volumes_per_extruder, &p.flush_per_filament}) for (const auto &x : *mp) { s.add(x.first); s.add(x.second); }
    for (const auto &x : p.used_filaments_per_role) { s.add(x.first); s.add(x.second.first); s.add(x.second.second); }
    s.add(p.total_travel_distance); s.add(p.total_travel_moves); s.add(r.initial_layer_time);
    std::map<int, float> skip; for (auto &x : r.skippable_part_time) skip[int(x.first)] = x.second; for (auto &x : skip) { s.add(x.first); s.add(x.second); }
    printf("HASH\tmoves=%zu\t%016llx\t%016llx\t%016llx\t%016llx\ttime=%.9g,%.9g\n", r.moves.size(), (unsigned long long)m.h, (unsigned long long)t.h, (unsigned long long)o.h, (unsigned long long)s.h, double(p.modes[0].time), double(p.modes[1].time));
}
