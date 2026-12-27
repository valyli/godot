/**************************************************************************/
/*  exp0078_prof.h                                                        */
/**************************************************************************/

#pragma once

// EXP-0078 main-loop phase profiler (diagnostic only, off by default).
// Accumulates per-thread CPU time and wall time for the phases of
// Main::iteration and the 2D render path, plus wall time per processing
// node bucket (script or class). Prints averages per frame to the log every
// `debug/exp0078/phase_profile_secs` seconds (0 = off, re-read at runtime).

#include "core/string/ustring.h"
#include "core/typedefs.h"

#include <cstdint>

namespace Exp0078Prof {

enum Phase {
	ITER, // Whole Main::iteration().
	PHYS, // Physics loop (all steps).
	PHYS_SYNC, // iteration_prepare + PhysicsServer sync/flush_queries.
	PHYS_MAIN, // MainLoop::physics_process (scene tree physics frame).
	PHYS_NODES, //   SceneTree::_process(true).
	PHYS_TT, //   physics timers + tweens.
	PHYS_STEP, // PhysicsServer2D end_sync + step.
	PHYS_END, // message queue flush + iteration_end.
	PROC, // MainLoop::process (scene tree idle frame).
	PROC_SIG, //   process_frame signal.
	PROC_NODES, //   SceneTree::_process(false).
	PROC_TT, //   idle timers + tweens.
	PROC_DEL, //   delete queue + idle callbacks + accessibility.
	XFORM, // SceneTree::flush_transform_notifications (all callers).
	MQ, // MessageQueue::flush after process.
	RS_SYNC, // RenderingServer::sync.
	DRAW, // RenderingServer::draw.
	DRAW_UPD, //   scene/canvas update + particles.
	DRAW_VP, //   viewport->draw_viewports.
	CULL, //     RendererCanvasCull::_render_canvas_item_tree.
	ITEMS, //       canvas_render_items.
	GL_BEGIN, //         canvas_begin (bind/clear target).
	GL_RECORD, //         _record_item_commands loop.
	GL_UPLOAD, //         instance data map + copy.
	GL_SUBMIT, //         batch loop (state + draw calls).
	DRAW_END, //   rasterizer end_frame + visibility notifiers + post draw.
	TAIL, // GDExtension / script frame + AudioServer::update.
	GAP, // Between iterations on the main thread (swap, Java, input).
	PHASE_MAX
};

extern bool enabled;

uint64_t thread_ns();
uint64_t wall_ns();
void add(int p_phase, uint64_t p_cpu_ns, uint64_t p_wall_ns);

struct Scope {
	int phase;
	uint64_t c0 = 0;
	uint64_t w0 = 0;
	_FORCE_INLINE_ Scope(int p_phase) :
			phase(p_phase) {
		if (unlikely(enabled)) {
			c0 = thread_ns();
			w0 = wall_ns();
		}
	}
	_FORCE_INLINE_ ~Scope() {
		if (unlikely(enabled) && w0) {
			add(phase, thread_ns() - c0, wall_ns() - w0);
		}
	}
	// Close the current phase and start another one.
	_FORCE_INLINE_ void lap(int p_next) {
		if (unlikely(enabled) && w0) {
			uint64_t c = thread_ns();
			uint64_t w = wall_ns();
			add(phase, c - c0, w - w0);
			c0 = c;
			w0 = w;
		}
		phase = p_next;
	}
	_FORCE_INLINE_ void end() {
		if (unlikely(enabled) && w0) {
			add(phase, thread_ns() - c0, wall_ns() - w0);
		}
		w0 = 0;
	}
};

// Per processing node bucket, wall time only. p_key: script pointer (script
// notification) or class name pointer (internal notification).
bool has_bucket(const void *p_key, bool p_physics);
void new_bucket(const void *p_key, bool p_physics, const String &p_name);
void node_add(const void *p_key, bool p_physics, uint64_t p_wall_ns);

// Called at the start / end of Main::iteration().
void frame_begin();
void frame_end();

} //namespace Exp0078Prof
