/**************************************************************************/
/*  u_animator_core.h                                                     */
/**************************************************************************/
/* EXP-0078 fork module (not upstream): native per-frame core of a Unity  */
/* Animator (Mecanim state machine) emulation driven from GDScript.       */
/* A line-by-line port of the hot path of the game's u_animator.gd: same  */
/* controller JSON, same parameter Dictionary (shared with the script),   */
/* same transitions / blend-tree / event rules, so results match the      */
/* GDScript version while costing far less main-thread time.              */
/**************************************************************************/

#pragma once

#include "core/object/ref_counted.h"
#include "core/templates/local_vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

class AnimationPlayer;
class Animation;
class Node;

class UAnimatorCore : public RefCounted {
	GDCLASS(UAnimatorCore, RefCounted);

	struct Src {
		bool has = false;
		String st;
		double n = 0.0;
		String out;
	};

	struct Layer {
		Dictionary d;
		AnimationPlayer *player = nullptr;
		String cur;
		double t = 0.0;
		double len = 1.0;
		double blend = 0.0;
		int child = -1;
		double efix = -1.0;
		String an;
		bool first = false;
		Src src;
		double sp = -1.0;
		bool has_gate = false;
		LocalVector<Variant> gate;
		bool skip = false;
		double pend = 0.0;
	};

	AnimationPlayer *owner = nullptr;
	ObjectID owner_id;
	Dictionary ctrl;
	Dictionary params;
	Dictionary ptypes;
	Dictionary owing;
	Array fade;
	ObjectID vis;
	Dictionary vis_anims;
	uint64_t vis_frame = 0;
	LocalVector<Layer *> layers;
	LocalVector<Layer *> dead; // layers replaced by rebind() while an animation event was running; freed when the outermost call returns
	int depth = 0;
	uint64_t gen = 0;
	void _gc();
	bool enabled = true;
	double anim_speed = 1.0;
	int update_mode = 0;
	uint64_t last_us = 0;

	Dictionary _state(const Layer &L, const String &p_name) const;
	bool _offscreen() const;
	void _flush(Layer &L);
	void _cull_fade();
	void _tick_layer(Layer &L, double p_dt);
	double _state_speed(const Layer &L) const;
	void _compile(Layer &L);
	bool _cond_ok(const Array &p_conds) const;
	static bool _exit_ok(const Dictionary &p_tr, double p_prev, double p_now);
	Variant _pick(const Layer &L, double p_prev, double p_now) const;
	void _fire(Layer &L, const Dictionary &p_tr);
	String _motion_anim(Layer &L, const Dictionary &p_s) const;
	int _blend_pick(const Dictionary &p_m) const;
	void _update_blend_child(Layer &L);
	void _enter(Layer &L, const String &p_name, double p_blend, double p_offset);
	void _fire_keys(Layer &L, double p_t0, double p_t1);
	void _blend_extra_events(Layer &L, double p_n0, double p_n1, bool p_first);
	LocalVector<double> _blend_weights(const Dictionary &p_m, double p_v) const;
	double _ev_param(const Dictionary &p_m) const;
	void _src_events(Layer &L, double p_dt);
	void _fire_anim_keys(Layer &L, const Ref<Animation> &p_a, double p_t0, double p_t1, bool p_incl0);

protected:
	static void _bind_methods();

public:
	void setup(Object *p_owner, const Dictionary &p_ctrl, const Dictionary &p_params, const Dictionary &p_ptypes, const Dictionary &p_owing, const Array &p_fade, int p_update_mode);
	void set_vis(Object *p_vis, const Dictionary &p_vis_anims);
	void set_vis_frame(int64_t p_frame);
	void set_enabled(bool p_enabled);
	void set_anim_speed(double p_speed);
	void rebind(const Array &p_players);
	void process(double p_delta, double p_fixed_step);
	void physics(double p_delta);
	void tick(double p_dt);
	void flush_all();
	bool owed() const;
	String current_state(int p_layer) const;
	double normalized_time(int p_layer) const;

	~UAnimatorCore();
};
