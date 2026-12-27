/**************************************************************************/
/*  exp0078_prof.cpp                                                      */
/**************************************************************************/

#include "exp0078_prof.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"

#include <ctime>

namespace Exp0078Prof {

bool enabled = false;

static const char *phase_names[PHASE_MAX] = {
	"iter", "phys", "phys_sync", "phys_main", "phys_nodes", "phys_tt", "phys_step", "phys_end",
	"proc", "proc_sig", "proc_nodes", "proc_tt", "proc_del", "xform", "mq", "rs_sync",
	"draw", "draw_upd", "draw_vp", "cull", "items", "gl_begin", "gl_record", "gl_upload", "gl_submit", "draw_end",
	"tail", "gap"
};

static uint64_t acc_cpu[PHASE_MAX] = {};
static uint64_t acc_wall[PHASE_MAX] = {};
static uint64_t frames = 0;
static uint64_t window_start = 0;
static uint64_t last_end_cpu = 0;
static uint64_t last_end_wall = 0;
static uint64_t check_frames = 0;
static double interval = 0.0;

struct Bucket {
	String name;
	uint64_t wall = 0;
	uint64_t calls = 0;
};
static HashMap<uint64_t, uint32_t> bucket_index;
static LocalVector<Bucket> buckets;

uint64_t thread_ns() {
#if defined(UNIX_ENABLED)
	struct timespec ts;
	clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
	return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec);
#else
	return OS::get_singleton()->get_ticks_usec() * 1000ull;
#endif
}

uint64_t wall_ns() {
#if defined(UNIX_ENABLED)
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return uint64_t(ts.tv_sec) * 1000000000ull + uint64_t(ts.tv_nsec) + 1; // Never 0 (0 = scope not started).
#else
	return OS::get_singleton()->get_ticks_usec() * 1000ull + 1;
#endif
}

void add(int p_phase, uint64_t p_cpu_ns, uint64_t p_wall_ns) {
	acc_cpu[p_phase] += p_cpu_ns;
	acc_wall[p_phase] += p_wall_ns;
}

bool has_bucket(const void *p_key, bool p_physics) {
	return bucket_index.has(uint64_t(uintptr_t(p_key)) ^ (p_physics ? 1ull : 0ull));
}

void new_bucket(const void *p_key, bool p_physics, const String &p_name) {
	uint64_t k = uint64_t(uintptr_t(p_key)) ^ (p_physics ? 1ull : 0ull);
	if (bucket_index.has(k)) {
		return;
	}
	Bucket b;
	b.name = (p_physics ? "P:" : "") + p_name;
	bucket_index.insert(k, buckets.size());
	buckets.push_back(b);
}

void node_add(const void *p_key, bool p_physics, uint64_t p_wall_ns) {
	HashMap<uint64_t, uint32_t>::Iterator it = bucket_index.find(uint64_t(uintptr_t(p_key)) ^ (p_physics ? 1ull : 0ull));
	if (it) {
		Bucket &b = buckets[it->value];
		b.wall += p_wall_ns;
		b.calls++;
	}
}

static void reset() {
	for (int i = 0; i < PHASE_MAX; i++) {
		acc_cpu[i] = 0;
		acc_wall[i] = 0;
	}
	for (Bucket &b : buckets) {
		b.wall = 0;
		b.calls = 0;
	}
	frames = 0;
	window_start = wall_ns();
}

static double read_interval() {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (!ps || !ps->has_setting("debug/exp0078/phase_profile_secs")) {
		return 0.0;
	}
	return double(ps->get_setting("debug/exp0078/phase_profile_secs"));
}

void frame_begin() {
	if (!enabled) {
		return;
	}
	if (last_end_wall) {
		add(GAP, thread_ns() - last_end_cpu, wall_ns() - last_end_wall);
	}
}

static void print_window(double p_secs) {
	const double f = frames ? double(frames) : 1.0;
	String s = vformat("EXP0078_PHASE secs=%.2f frames=%d us_per_frame cpu/wall:", p_secs, int64_t(frames));
	for (int i = 0; i < PHASE_MAX; i++) {
		s += vformat(" %s=%d/%d", phase_names[i], int64_t(acc_cpu[i] / 1000.0 / f), int64_t(acc_wall[i] / 1000.0 / f));
	}
	print_line(s);

	struct Entry {
		uint64_t wall;
		uint32_t idx;
		bool operator<(const Entry &p_other) const { return wall > p_other.wall; }
	};
	LocalVector<Entry> order;
	for (uint32_t i = 0; i < buckets.size(); i++) {
		if (buckets[i].calls) {
			order.push_back({ buckets[i].wall, i });
		}
	}
	order.sort();
	String n = vformat("EXP0078_NODES frames=%d us_per_frame(calls_per_frame):", int64_t(frames));
	uint64_t rest = 0;
	for (uint32_t i = 0; i < order.size(); i++) {
		const Bucket &b = buckets[order[i].idx];
		if (i < 24) {
			n += vformat(" %s=%.1f(%.1f)", b.name.replace(" ", "_"), b.wall / 1000.0 / f, b.calls / f);
		} else {
			rest += b.wall;
		}
	}
	n += vformat(" other=%.1f", rest / 1000.0 / f);
	print_line(n);
}

void frame_end() {
	if (!enabled) {
		if (++check_frames >= 60) {
			check_frames = 0;
			interval = read_interval();
			if (interval > 0.0) {
				enabled = true;
				last_end_wall = 0;
				reset();
			}
		}
		return;
	}
	frames++;
	uint64_t w = wall_ns();
	double secs = (w - window_start) / 1e9;
	if (secs >= interval) {
		print_window(secs);
		interval = read_interval();
		reset();
		if (interval <= 0.0) {
			enabled = false;
			return;
		}
	}
	last_end_cpu = thread_ns();
	last_end_wall = wall_ns();
}

} //namespace Exp0078Prof
