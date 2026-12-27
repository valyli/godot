/**************************************************************************/
/*  u_animator_core.cpp                                                   */
/**************************************************************************/
/* EXP-0078 fork module (not upstream). See u_animator_core.h.            */
/* Every function mirrors the GDScript function of the same name in the   */
/* game's scripts/u/u_animator.gd; keep the two in sync.                  */
/**************************************************************************/

#include "u_animator_core.h"

#include "core/object/class_db.h"
#include "core/os/os.h"
#include "scene/2d/visible_on_screen_notifier_2d.h"
#include "scene/animation/animation_player.h"
#include "scene/gui/control.h"
#include "scene/main/canvas_item.h"
#include "servers/rendering/rendering_server.h"

namespace {

// Same constants as u_animator.gd.
constexpr double BLEND_PARAM_EPS = 0.01;
constexpr double BLEND_EVENT_MIN_W = 0.000001;

// Controller JSON keys (JSON.parse_string gives String keys).
struct Keys {
	Variant states = String("states");
	Variant any = String("any");
	Variant transitions = String("transitions");
	Variant speed = String("speed");
	Variant speed_param = String("speed_param");
	Variant motion = String("motion");
	Variant children = String("children");
	Variant param = String("param");
	Variant threshold = String("threshold");
	Variant timescale = String("timescale");
	Variant has_exit = String("has_exit");
	Variant exit_time = String("exit_time");
	Variant conds = String("conds");
	Variant dst = String("dst");
	Variant can_self = String("can_self");
	Variant is_exit = String("is_exit");
	Variant duration = String("duration");
	Variant fixed = String("fixed");
	Variant offset = String("offset");
	Variant def = String("default");
	Variant layers = String("layers");
	Variant empty = String();
};

const Keys &K() {
	static Keys k;
	return k;
}

String str_of(const Variant &p_v) {
	if (p_v.get_type() == Variant::STRING || p_v.get_type() == Variant::STRING_NAME) {
		return p_v;
	}
	return String();
}

// GDScript `x.get("speed_param", "") != ""`
bool non_empty(const Variant &p_v) {
	return p_v != K().empty;
}

Array method_params(const Ref<Animation> &p_a, int p_track, int p_key) {
	Vector<Variant> v = p_a->method_track_get_params(p_track, p_key);
	Array r;
	r.resize(v.size());
	for (int i = 0; i < v.size(); i++) {
		r[i] = v[i];
	}
	return r;
}

} // namespace

Dictionary UAnimatorCore::_state(const Layer &L, const String &p_name) const {
	Dictionary states = L.d.get(K().states, Dictionary());
	return states.get(p_name, Dictionary());
}

bool UAnimatorCore::_offscreen() const {
	VisibleOnScreenNotifier2D *v = ObjectDB::get_instance<VisibleOnScreenNotifier2D>(vis);
	return v != nullptr && Engine::get_singleton()->get_frames_drawn() > vis_frame + 1 && v->is_inside_tree() && !v->is_on_screen();
}

void UAnimatorCore::_flush(Layer &L) {
	Ref<Animation> a;
	if (L.player->has_animation(L.an)) {
		a = L.player->get_animation(L.an);
	}
	if (a.is_valid() && String(L.player->get_current_animation()) == L.an) {
		L.player->seek(Math::fposmod(L.player->get_current_animation_position() + L.pend, a->get_length()), true);
	}
	L.pend = 0.0;
}

void UAnimatorCore::_cull_fade() {
	for (int i = 0; i < fade.size(); i++) {
		Array e = fade[i];
		CanvasItem *n = Object::cast_to<CanvasItem>(e[0].get_validated_object());
		if (n == nullptr) {
			continue;
		}
		bool want;
		if (int(e[2]) == 0) {
			want = n->is_visible() && n->get_self_modulate().a >= 0.007;
		} else {
			Control *c = Object::cast_to<Control>(n);
			Vector2 s = c ? c->get_scale() : Vector2();
			want = n->is_visible() && Math::abs(s.x) > 0.0001 && Math::abs(s.y) > 0.0001;
		}
		if (want != bool(e[1])) {
			e[1] = want;
			RS::get_singleton()->canvas_item_set_visible(n->get_canvas_item(), want);
		}
	}
}

void UAnimatorCore::_tick_layer(Layer &L, double p_dt) {
	if (L.cur.is_empty()) {
		return;
	}
	if (L.has_gate && L.blend <= 0.0 && L.efix < 0.0) {
		bool idle = true;
		for (const Variant &p : L.gate) {
			if (params.get(p, false).booleanize()) {
				idle = false;
				break;
			}
		}
		if (idle) {
			double fdt = p_dt * L.sp;
			L.t += fdt;
			L.first = false;
			if (L.skip && _offscreen()) {
				if (L.pend <= 0.0) {
					owing[Variant(owner)] = true;
				}
				L.pend += fdt;
				return;
			}
			if (L.pend > 0.0) {
				_flush(L);
			}
			L.player->advance(fdt);
			return;
		}
	}
	if (L.pend > 0.0) {
		_flush(L);
	}
	double prev = L.t / MAX(L.len, 0.0001);
	double sdt = p_dt * _state_speed(L);
	L.t += sdt;
	double now = L.t / MAX(L.len, 0.0001);
	if (L.blend > 0.0) {
		L.blend -= p_dt;
		if (L.src.has) {
			_src_events(L, p_dt);
		}
	} else {
		Variant tr = _pick(L, prev, now);
		if (tr.get_type() != Variant::NIL) {
			_fire(L, tr);
			L.player->advance(0.0);
			return;
		}
	}
	_update_blend_child(L);
	if (L.efix >= 0.0 && sdt > 0.0) {
		_fire_keys(L, L.efix, L.efix + sdt);
		L.efix = -1.0;
	}
	if (L.child >= 0 && sdt > 0.0) {
		_blend_extra_events(L, prev, now, L.first);
	}
	L.first = false;
	L.player->advance(sdt);
}

double UAnimatorCore::_state_speed(const Layer &L) const {
	Dictionary s = _state(L, L.cur);
	double sp = s.get(K().speed, 1.0);
	Variant spp = s.get(K().speed_param, K().empty);
	if (non_empty(spp)) {
		sp *= double(params.get(spp, 1.0));
	}
	if (L.child >= 0) {
		Dictionary m = s.get(K().motion, Dictionary());
		Array ch = m.get(K().children, Array());
		sp *= double(Dictionary(ch[L.child]).get(K().timescale, 1.0));
	}
	return sp;
}

void UAnimatorCore::_compile(Layer &L) {
	L.sp = -1.0;
	L.has_gate = false;
	L.gate.clear();
	L.skip = ObjectDB::get_instance(vis) != nullptr && vis_anims.get(L.an, false).booleanize();
	Dictionary s = _state(L, L.cur);
	if (L.child >= 0 || non_empty(s.get(K().speed_param, K().empty))) {
		return;
	}
	LocalVector<Variant> gate;
	Array lists[2] = { L.d.get(K().any, Array()), s.get(K().transitions, Array()) };
	for (const Array &list : lists) {
		for (int i = 0; i < list.size(); i++) {
			Dictionary tr = list[i];
			if (tr.get(K().has_exit, false).booleanize()) {
				return;
			}
			Variant p;
			Array conds = tr.get(K().conds, Array());
			for (int j = 0; j < conds.size(); j++) {
				Array c = conds[j];
				if (int(c[0]) == 1) {
					p = c[1];
					break;
				}
			}
			if (p.get_type() == Variant::NIL) {
				return;
			}
			if (!gate.has(p)) {
				gate.push_back(p);
			}
		}
	}
	L.sp = double(s.get(K().speed, 1.0));
	L.gate = gate;
	L.has_gate = true;
}

bool UAnimatorCore::_cond_ok(const Array &p_conds) const {
	for (int i = 0; i < p_conds.size(); i++) {
		Array c = p_conds[i];
		int mode = c[0];
		Variant v = params.get(c[1], Variant());
		if (v.get_type() == Variant::NIL) {
			return false;
		}
		double th = c[2];
		switch (mode) {
			case 1:
				if (!v.booleanize()) {
					return false;
				}
				break;
			case 2:
				if (v.booleanize()) {
					return false;
				}
				break;
			case 3:
				if (!(double(v) > th)) {
					return false;
				}
				break;
			case 4:
				if (!(double(v) < th)) {
					return false;
				}
				break;
			case 6:
				if (!(int64_t(v) == int64_t(th))) {
					return false;
				}
				break;
			case 7:
				if (!(int64_t(v) != int64_t(th))) {
					return false;
				}
				break;
			default:
				break;
		}
	}
	return true;
}

bool UAnimatorCore::_exit_ok(const Dictionary &p_tr, double p_prev, double p_now) {
	if (!p_tr.get(K().has_exit, false).booleanize()) {
		return true;
	}
	double et = p_tr.get(K().exit_time, 0.0);
	if (et >= 1.0) {
		return p_prev < et && p_now >= et;
	}
	// < 1: checked once per loop when the normalized time passes et
	return Math::floor(p_now - et) > Math::floor(p_prev - et) && p_now >= et;
}

Variant UAnimatorCore::_pick(const Layer &L, double p_prev, double p_now) const {
	Array any = L.d.get(K().any, Array());
	Variant cur = L.cur;
	for (int i = 0; i < any.size(); i++) {
		Dictionary tr = any[i];
		if (tr.get(K().dst, Variant()) == cur && !tr.get(K().can_self, true).booleanize()) {
			continue;
		}
		if (_exit_ok(tr, p_prev, p_now) && _cond_ok(tr.get(K().conds, Array()))) {
			return tr;
		}
	}
	Dictionary s = _state(L, L.cur);
	Array trs = s.get(K().transitions, Array());
	for (int i = 0; i < trs.size(); i++) {
		Dictionary tr = trs[i];
		Array conds = tr.get(K().conds, Array());
		if (tr.get(K().has_exit, false).booleanize() && conds.is_empty()) {
			if (_exit_ok(tr, p_prev, p_now)) {
				return tr;
			}
		} else if (_exit_ok(tr, p_prev, p_now) && _cond_ok(conds)) {
			return tr;
		}
	}
	return Variant();
}

void UAnimatorCore::_fire(Layer &L, const Dictionary &p_tr) {
	Array conds = p_tr.get(K().conds, Array());
	for (int i = 0; i < conds.size(); i++) {
		Array c = conds[i];
		if (int(ptypes.get(c[1], 0)) == 9) {
			params[c[1]] = false;
		}
	}
	String dst = str_of(p_tr.get(K().dst, Variant()));
	if (dst.is_empty() || p_tr.get(K().is_exit, false).booleanize()) {
		dst = str_of(L.d.get(K().def, K().empty));
	}
	double dur = p_tr.get(K().duration, 0.0);
	if (!p_tr.get(K().fixed, true).booleanize()) {
		dur *= L.len;
	}
	Src src;
	if (L.child >= 0 && dur > 0.0) {
		src.has = true;
		src.st = L.cur;
		src.n = L.t / MAX(L.len, 0.0001);
		src.out = L.an;
	}
	_enter(L, dst, dur, double(p_tr.get(K().offset, 0.0)));
	L.src = src;
}

String UAnimatorCore::_motion_anim(Layer &L, const Dictionary &p_s) const {
	Variant m = p_s.get(K().motion, Variant());
	if (m.get_type() == Variant::NIL) {
		L.child = -1;
		return String();
	}
	if (m.get_type() == Variant::STRING) {
		L.child = -1;
		return m;
	}
	L.child = _blend_pick(m);
	if (L.child < 0) {
		return String();
	}
	Array ch = Dictionary(m).get(K().children, Array());
	return str_of(Dictionary(ch[L.child]).get(K().motion, Variant()));
}

int UAnimatorCore::_blend_pick(const Dictionary &p_m) const {
	Array ch = p_m.get(K().children, Array());
	if (ch.is_empty()) {
		return -1;
	}
	double v = params.get(p_m.get(K().param, Variant()), 0.0);
	int best = 0;
	double bd = Math::INF;
	for (int i = 0; i < ch.size(); i++) {
		double d = Math::abs(double(Dictionary(ch[i]).get(K().threshold, 0.0)) - v);
		if (d < bd) {
			bd = d;
			best = i;
		}
	}
	return best;
}

void UAnimatorCore::_update_blend_child(Layer &L) {
	if (L.child < 0) {
		return;
	}
	Dictionary m = _state(L, L.cur).get(K().motion, Dictionary());
	int c = _blend_pick(m);
	if (c != L.child && c >= 0) {
		double nt = L.t / MAX(L.len, 0.0001);
		L.child = c;
		Array ch = m.get(K().children, Array());
		String an = str_of(Dictionary(ch[c]).get(K().motion, Variant()));
		if (!an.is_empty() && L.player->has_animation(an)) {
			L.an = an;
			L.len = L.player->get_animation(an)->get_length();
			L.player->play(an, 0.1);
			L.t = Math::fposmod(nt, 1.0) * L.len;
			L.player->seek(L.t, false);
		}
	}
}

void UAnimatorCore::_enter(Layer &L, const String &p_name, double p_blend, double p_offset) {
	Dictionary states = L.d.get(K().states, Dictionary());
	if (!states.has(p_name)) {
		return;
	}
	L.cur = p_name;
	String an = _motion_anim(L, states[p_name]);
	L.len = 1.0;
	L.blend = p_blend;
	L.efix = -1.0;
	L.an = an;
	L.first = true;
	if (!an.is_empty() && L.player->has_animation(an)) {
		L.len = MAX(L.player->get_animation(an)->get_length(), 0.0001);
		L.player->play(an, p_blend);
		L.t = p_offset * L.len;
		if (p_offset > 0.0) {
			L.player->seek(L.t, false);
		}
		if (p_blend > 0.0) {
			L.efix = L.t;
		}
	} else {
		L.t = p_offset;
	}
	_compile(L);
}

void UAnimatorCore::_fire_keys(Layer &L, double p_t0, double p_t1) {
	if (!L.player->has_animation(L.an)) {
		return;
	}
	Ref<Animation> a = L.player->get_animation(L.an);
	if (a.is_null()) {
		return;
	}
	Node *root = L.player->get_node_or_null(L.player->get_root_node());
	if (root == nullptr) {
		return;
	}
	for (int i = 0; i < a->get_track_count(); i++) {
		if (a->track_get_type(i) != Animation::TYPE_METHOD || !a->track_is_enabled(i)) {
			continue;
		}
		for (int k = 0; k < a->track_get_key_count(i); k++) {
			double kt = a->track_get_key_time(i, k);
			if (kt >= p_t0 - 0.00001 && kt <= p_t1 + 0.00001) {
				Node *tgt = root->get_node_or_null(a->track_get_path(i));
				if (tgt != nullptr) {
					tgt->callv(a->method_track_get_name(i, k), method_params(a, i, k));
				}
			}
		}
	}
}

void UAnimatorCore::_blend_extra_events(Layer &L, double p_n0, double p_n1, bool p_first) {
	Dictionary m = _state(L, L.cur).get(K().motion, Dictionary());
	Array ch = m.get(K().children, Array());
	if (ch.size() < 2) {
		return;
	}
	double v = _ev_param(m);
	for (int i = 0; i < ch.size() - 1; i++) {
		double a = Dictionary(ch[i]).get(K().threshold, 0.0);
		double b = Dictionary(ch[i + 1]).get(K().threshold, 0.0);
		if (v > a && v < b) {
			int other = L.child == i ? i + 1 : (L.child == i + 1 ? i : -1);
			if (other < 0) {
				return;
			}
			double w_other = other == i + 1 ? (v - a) / (b - a) : (b - v) / (b - a);
			if (w_other < BLEND_EVENT_MIN_W) {
				return;
			}
			String an = str_of(Dictionary(ch[other]).get(K().motion, Variant()));
			if (an.is_empty() || !L.player->has_animation(an)) {
				return;
			}
			Ref<Animation> a2 = L.player->get_animation(an);
			double len2 = MAX(a2->get_length(), 0.0001);
			// normalized time (n0, n1]; split at a loop boundary, the new loop starts at 0 inclusive
			double c0 = Math::floor(p_n0);
			double c1 = Math::floor(p_n1);
			if (c1 == c0) {
				_fire_anim_keys(L, a2, (p_n0 - c0) * len2, (p_n1 - c1) * len2, p_first);
			} else {
				_fire_anim_keys(L, a2, (p_n0 - c0) * len2, len2, p_first);
				_fire_anim_keys(L, a2, 0.0, (p_n1 - c1) * len2, true);
			}
			return;
		}
	}
}

LocalVector<double> UAnimatorCore::_blend_weights(const Dictionary &p_m, double p_v) const {
	Array ch = p_m.get(K().children, Array());
	LocalVector<double> w;
	w.resize(ch.size());
	for (uint32_t i = 0; i < w.size(); i++) {
		w[i] = 0.0;
	}
	if (ch.is_empty()) {
		return w;
	}
	if (p_v <= double(Dictionary(ch[0]).get(K().threshold, 0.0))) {
		w[0] = 1.0;
		return w;
	}
	if (p_v >= double(Dictionary(ch[ch.size() - 1]).get(K().threshold, 0.0))) {
		w[ch.size() - 1] = 1.0;
		return w;
	}
	for (int i = 0; i < ch.size() - 1; i++) {
		double a = Dictionary(ch[i]).get(K().threshold, 0.0);
		double b = Dictionary(ch[i + 1]).get(K().threshold, 0.0);
		if (p_v >= a && p_v <= b) {
			w[i] = (b - p_v) / (b - a);
			w[i + 1] = (p_v - a) / (b - a);
			break;
		}
	}
	return w;
}

double UAnimatorCore::_ev_param(const Dictionary &p_m) const {
	double v = params.get(p_m.get(K().param, Variant()), 0.0);
	return Math::abs(v) < BLEND_PARAM_EPS ? 0.0 : v;
}

void UAnimatorCore::_src_events(Layer &L, double p_dt) {
	Dictionary states = L.d.get(K().states, Dictionary());
	Dictionary st = states.get(L.src.st, Dictionary());
	Variant mv = st.get(K().motion, Variant());
	if (mv.get_type() != Variant::DICTIONARY) {
		return;
	}
	Dictionary m = mv;
	Array ch = m.get(K().children, Array());
	LocalVector<double> w = _blend_weights(m, _ev_param(m));
	double dur = 0.0;
	for (int i = 0; i < ch.size(); i++) {
		Dictionary c = ch[i];
		String an = str_of(c.get(K().motion, Variant()));
		if (w[i] > 0.0 && !an.is_empty() && L.player->has_animation(an)) {
			dur += w[i] * L.player->get_animation(an)->get_length() / MAX(double(c.get(K().timescale, 1.0)), 0.0001);
		}
	}
	if (dur <= 0.0) {
		return;
	}
	double sp = st.get(K().speed, 1.0);
	Variant spp = st.get(K().speed_param, K().empty);
	if (non_empty(spp)) {
		sp *= double(params.get(spp, 1.0));
	}
	double n0 = L.src.n;
	double n1 = n0 + p_dt * sp / dur;
	L.src.n = n1;
	bool skipped = false; // the Move tree has New Run twice: skip only the one being faded out
	String out = L.src.out;
	for (int i = 0; i < ch.size(); i++) {
		String an = str_of(Dictionary(ch[i]).get(K().motion, Variant()));
		if (w[i] < BLEND_EVENT_MIN_W || an.is_empty() || !L.player->has_animation(an)) {
			continue;
		}
		if (an == out && !skipped) {
			skipped = true;
			continue;
		}
		Ref<Animation> a2 = L.player->get_animation(an);
		double len2 = MAX(a2->get_length(), 0.0001);
		double c0 = Math::floor(n0);
		double c1 = Math::floor(n1);
		if (c1 == c0) {
			_fire_anim_keys(L, a2, (n0 - c0) * len2, (n1 - c1) * len2, false);
		} else {
			_fire_anim_keys(L, a2, (n0 - c0) * len2, len2, false);
			_fire_anim_keys(L, a2, 0.0, (n1 - c1) * len2, true);
		}
	}
}

void UAnimatorCore::_fire_anim_keys(Layer &L, const Ref<Animation> &p_a, double p_t0, double p_t1, bool p_incl0) {
	Node *root = L.player->get_node_or_null(L.player->get_root_node());
	if (root == nullptr) {
		return;
	}
	for (int i = 0; i < p_a->get_track_count(); i++) {
		if (p_a->track_get_type(i) != Animation::TYPE_METHOD || !p_a->track_is_enabled(i)) {
			continue;
		}
		for (int k = 0; k < p_a->track_get_key_count(i); k++) {
			double kt = p_a->track_get_key_time(i, k);
			if ((kt > p_t0 + 0.000001 || (p_incl0 && kt >= p_t0 - 0.000001)) && kt <= p_t1 + 0.000001) {
				Node *tgt = root->get_node_or_null(p_a->track_get_path(i));
				if (tgt != nullptr) {
					tgt->callv(p_a->method_track_get_name(i, k), method_params(p_a, i, k));
				}
			}
		}
	}
}

void UAnimatorCore::_gc() {
	if (depth > 0) {
		return;
	}
	for (Layer *L : dead) {
		memdelete(L);
	}
	dead.clear();
}

void UAnimatorCore::setup(Object *p_owner, const Dictionary &p_ctrl, const Dictionary &p_params, const Dictionary &p_ptypes, const Dictionary &p_owing, const Array &p_fade, int p_update_mode) {
	owner = Object::cast_to<AnimationPlayer>(p_owner);
	ERR_FAIL_NULL(owner);
	ctrl = p_ctrl;
	params = p_params;
	ptypes = p_ptypes;
	owing = p_owing;
	fade = p_fade;
	update_mode = p_update_mode;
	last_us = OS::get_singleton()->get_ticks_usec();
}

void UAnimatorCore::set_vis(Object *p_vis, const Dictionary &p_vis_anims) {
	vis = p_vis ? p_vis->get_instance_id() : ObjectID();
	vis_anims = p_vis_anims;
}

void UAnimatorCore::set_vis_frame(int64_t p_frame) {
	vis_frame = p_frame;
}

void UAnimatorCore::set_enabled(bool p_enabled) {
	enabled = p_enabled;
}

void UAnimatorCore::set_anim_speed(double p_speed) {
	anim_speed = p_speed;
}

void UAnimatorCore::rebind(const Array &p_players) {
	for (Layer *L : layers) {
		dead.push_back(L);
	}
	layers.clear();
	gen++;
	_gc();
	Array lds = ctrl.get(K().layers, Array());
	depth++;
	for (int i = 0; i < lds.size() && i < p_players.size(); i++) {
		Layer *L = memnew(Layer);
		L->d = lds[i];
		L->player = Object::cast_to<AnimationPlayer>(p_players[i].get_validated_object());
		if (L->player == nullptr) {
			memdelete(L);
			break;
		}
		layers.push_back(L);
		String def = str_of(L->d.get(K().def, K().empty));
		if (!def.is_empty()) {
			_enter(*L, def, 0.0, 0.0);
		}
	}
	depth--;
	_gc();
}

void UAnimatorCore::process(double p_delta, double p_fixed_step) {
	if (update_mode == 1) {
		return;
	}
	double dt = p_delta;
	uint64_t now = OS::get_singleton()->get_ticks_usec();
	if (update_mode == 2) {
		dt = p_fixed_step > 0.0 ? p_fixed_step : MIN((now - last_us) / 1e6, 1.0);
	}
	last_us = now;
	tick(dt);
}

void UAnimatorCore::physics(double p_delta) {
	if (update_mode == 1) {
		tick(p_delta);
	}
}

void UAnimatorCore::tick(double p_dt) {
	if (!enabled || ctrl.is_empty() || owner == nullptr) {
		return;
	}
	depth++;
	// An animation event may call rebind(), which swaps the layer list (the old layers stay alive in `dead`); stop there.
	uint64_t g = gen;
	for (uint32_t i = 0; i < layers.size() && g == gen; i++) {
		_tick_layer(*layers[i], p_dt * anim_speed);
	}
	depth--;
	_gc();
	_cull_fade();
}

void UAnimatorCore::flush_all() {
	depth++;
	uint64_t g = gen;
	for (uint32_t i = 0; i < layers.size() && g == gen; i++) {
		if (layers[i]->pend > 0.0) {
			_flush(*layers[i]);
		}
	}
	depth--;
	_gc();
}

bool UAnimatorCore::owed() const {
	for (const Layer *L : layers) {
		if (L->pend > 0.0) {
			return true;
		}
	}
	return false;
}

String UAnimatorCore::current_state(int p_layer) const {
	return p_layer >= 0 && p_layer < (int)layers.size() ? layers[p_layer]->cur : String();
}

double UAnimatorCore::normalized_time(int p_layer) const {
	ERR_FAIL_INDEX_V(p_layer, (int)layers.size(), 0.0);
	const Layer *L = layers[p_layer];
	return L->t / MAX(L->len, 0.0001);
}

UAnimatorCore::~UAnimatorCore() {
	for (Layer *L : layers) {
		memdelete(L);
	}
	for (Layer *L : dead) {
		memdelete(L);
	}
}

void UAnimatorCore::_bind_methods() {
	ClassDB::bind_method(D_METHOD("setup", "owner", "ctrl", "params", "ptypes", "owing", "fade", "update_mode"), &UAnimatorCore::setup);
	ClassDB::bind_method(D_METHOD("set_vis", "vis", "vis_anims"), &UAnimatorCore::set_vis);
	ClassDB::bind_method(D_METHOD("set_vis_frame", "frame"), &UAnimatorCore::set_vis_frame);
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &UAnimatorCore::set_enabled);
	ClassDB::bind_method(D_METHOD("set_anim_speed", "speed"), &UAnimatorCore::set_anim_speed);
	ClassDB::bind_method(D_METHOD("rebind", "players"), &UAnimatorCore::rebind);
	ClassDB::bind_method(D_METHOD("process", "delta", "fixed_step"), &UAnimatorCore::process);
	ClassDB::bind_method(D_METHOD("physics", "delta"), &UAnimatorCore::physics);
	ClassDB::bind_method(D_METHOD("tick", "dt"), &UAnimatorCore::tick);
	ClassDB::bind_method(D_METHOD("flush_all"), &UAnimatorCore::flush_all);
	ClassDB::bind_method(D_METHOD("owed"), &UAnimatorCore::owed);
	ClassDB::bind_method(D_METHOD("current_state", "layer"), &UAnimatorCore::current_state);
	ClassDB::bind_method(D_METHOD("normalized_time", "layer"), &UAnimatorCore::normalized_time);
}
