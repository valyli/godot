/**************************************************************************/
/*  u_ps_collide.cpp                                                      */
/**************************************************************************/
/* EXP-0078 fork module (not upstream). See u_ps_collide.h.               */
/**************************************************************************/

#include "u_ps_collide.h"

#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "scene/2d/cpu_particles_2d.h"
#include "scene/resources/curve.h"
#include "scene/resources/gradient.h"
#include "scene/resources/world_2d.h"
#include "servers/physics_2d/direct_states/physics_direct_space_state_2d.h"

CPUParticles2D *UPsCollide::_ps() const {
	return ps_id.is_valid() ? ObjectDB::get_instance<CPUParticles2D>(ps_id) : nullptr;
}

void UPsCollide::setup(Node *p_ps) {
	CPUParticles2D *p = Object::cast_to<CPUParticles2D>(p_ps);
	ERR_FAIL_NULL(p);
	ps_id = p->get_instance_id();
	Array c = p->get_meta("ucollide");
	bounce = double(c[0]);
	dampen = double(c[1]);
	radius_scale = double(c[2]);
	mask = uint32_t(int64_t(c[3]) & 0xFFFFFFFF);
	if (p->get_texture().is_valid()) {
		tex_size = p->get_texture()->get_size();
	}
	// World-space simulation leaves the parent transform; drawing uses world coordinates directly.
	set_as_top_level(!p->get_use_local_coordinates());
	set_z_as_relative(true);
	set_z_index(0);
	set_process_mode(Node::PROCESS_MODE_INHERIT);
}

void UPsCollide::play() {
	playing = true;
	cycle_t = 0.0;
	emitted = 0;
}

void UPsCollide::stop() {
	playing = false;
}

void UPsCollide::emit(int p_n) {
	extra += p_n;
}

bool UPsCollide::is_alive() const {
	return playing || !parts.is_empty();
}

void UPsCollide::_step(double p_dt) {
	CPUParticles2D *p = _ps();
	if (p == nullptr) {
		return;
	}
	if (!p->is_visible_in_tree() && parts.is_empty() && !playing) {
		return;
	}
	_emit_step(p, p_dt);
	_sim(p, p_dt);
	// The script redraws every frame; an empty frame only needs one redraw to clear what was drawn before.
	if (!parts.is_empty() || drawn) {
		queue_redraw();
	}
}

void UPsCollide::_emit_step(CPUParticles2D *p_ps, double p_dt) {
	while (extra > 0) {
		extra -= 1;
		_spawn(p_ps);
	}
	if (!playing) {
		return;
	}
	const double life = MAX(p_ps->get_lifetime(), 0.001);
	cycle_t += p_dt;
	int want;
	if (p_ps->get_explosiveness_ratio() >= 0.999) {
		want = p_ps->get_amount();
	} else {
		want = MIN(p_ps->get_amount(), int(Math::floor(cycle_t / life * p_ps->get_amount())) + 1);
	}
	while (emitted < want) {
		emitted += 1;
		_spawn(p_ps);
	}
	if (cycle_t >= life) {
		if (p_ps->get_one_shot()) {
			playing = false;
		} else {
			cycle_t -= life;
			emitted = 0;
		}
	}
}

void UPsCollide::_spawn(CPUParticles2D *p_ps) {
	// Same random call order as the script (left to right), so both versions draw identical sequences.
	Vector2 lp;
	switch (p_ps->get_emission_shape()) {
		case CPUParticles2D::EMISSION_SHAPE_SPHERE: {
			const double a = double(Math::randf()) * Math::TAU;
			lp = Vector2::from_angle(a) * p_ps->get_emission_sphere_radius();
			lp = lp * Math::sqrt(double(Math::randf()));
		} break;
		case CPUParticles2D::EMISSION_SHAPE_SPHERE_SURFACE: {
			lp = Vector2::from_angle(double(Math::randf()) * Math::TAU) * p_ps->get_emission_sphere_radius();
		} break;
		case CPUParticles2D::EMISSION_SHAPE_RECTANGLE: {
			const Vector2 ext = p_ps->get_emission_rect_extents();
			const double rx = Math::random(-1.0, 1.0);
			const double ry = Math::random(-1.0, 1.0);
			lp = Vector2(rx * ext.x, ry * ext.y);
		} break;
		default:
			break;
	}
	const double spread = p_ps->get_spread();
	const double a = p_ps->get_direction().angle() + Math::deg_to_rad(Math::random(-spread, spread));
	const double vmin = p_ps->get_param_min(CPUParticles2D::PARAM_INITIAL_LINEAR_VELOCITY);
	const double vmax = p_ps->get_param_max(CPUParticles2D::PARAM_INITIAL_LINEAR_VELOCITY);
	Vector2 v = Vector2::from_angle(a) * Math::lerp(vmin, vmax, double(Math::randf()));
	if (is_set_as_top_level()) {
		const Transform2D xf = p_ps->get_global_transform();
		lp = xf.xform(lp);
		v = xf.basis_xform(v);
	}
	const double life = p_ps->get_lifetime() * (1.0 - p_ps->get_lifetime_randomness() * double(Math::randf()));
	Color col = p_ps->get_color();
	Ref<Gradient> ramp = p_ps->get_color_initial_ramp();
	if (ramp.is_valid()) {
		col *= ramp->get_color_at_offset(Math::randf());
	}
	Part part;
	part.pos = lp;
	part.vel = v;
	part.age = 0.0;
	part.life = MAX(life, 0.001);
	part.scale = Math::lerp(double(p_ps->get_param_min(CPUParticles2D::PARAM_SCALE)), double(p_ps->get_param_max(CPUParticles2D::PARAM_SCALE)), double(Math::randf()));
	part.color = col;
	part.angle = Math::deg_to_rad(Math::lerp(double(p_ps->get_param_min(CPUParticles2D::PARAM_ANGLE)), double(p_ps->get_param_max(CPUParticles2D::PARAM_ANGLE)), double(Math::randf())));
	parts.push_back(part);
}

double UPsCollide::_size(CPUParticles2D *p_ps, const Part &p_part) const {
	double s = p_part.scale;
	Ref<Curve> curve = p_ps->get_param_curve(CPUParticles2D::PARAM_SCALE);
	if (curve.is_valid()) {
		s *= curve->sample(p_part.age / p_part.life);
	}
	return MAX(tex_size.x, tex_size.y) * s;
}

void UPsCollide::_sim(CPUParticles2D *p_ps, double p_dt) {
	if (parts.is_empty()) {
		return;
	}
	const bool top = is_set_as_top_level();
	Vector2 g = p_ps->get_gravity();
	const Transform2D to_world = top ? Transform2D() : p_ps->get_global_transform();
	if (!top) {
		g = p_ps->get_global_transform().affine_inverse().basis_xform(g);
	}
	PhysicsDirectSpaceState2D *space = nullptr;
	Ref<World2D> world = get_world_2d();
	if (world.is_valid()) {
		space = world->get_direct_space_state();
	}
	PhysicsServer2DTypes::RayParameters q;
	q.collision_mask = mask;
	q.collide_with_areas = false;
	q.collide_with_bodies = true;
	q.hit_from_inside = false;
	uint32_t i = 0;
	while (i < parts.size()) {
		Part &p = parts[i];
		p.age += p_dt;
		if (p.age >= p.life) {
			parts.remove_at(i);
			continue;
		}
		Vector2 v = p.vel + g * p_dt;
		const Vector2 from = p.pos;
		Vector2 to = from + v * p_dt;
		if (v.length_squared() > 1e-6 && space) {
			const double r = _size(p_ps, p) * 0.5 * radius_scale;
			q.from = to_world.xform(from);
			q.to = to_world.xform(to + v.normalized() * r);
			PhysicsServer2DTypes::RayResult h;
			if (space->intersect_ray(q, h)) {
				const Vector2 n = h.normal;
				Vector2 wv = to_world.basis_xform(v);
				const Vector2 vn = n * wv.dot(n);
				wv = (wv - vn - vn * bounce) * (1.0 - dampen);
				const Vector2 wp = h.position + n * MAX(r, 0.5);
				const Transform2D inv = to_world.affine_inverse();
				to = inv.xform(wp);
				v = inv.basis_xform(wv);
			}
		}
		p.pos = to;
		p.vel = v;
		i += 1;
	}
}

void UPsCollide::_draw() {
	drawn = false;
	CPUParticles2D *p = _ps();
	if (p == nullptr || p->get_texture().is_null() || !p->is_visible()) {
		return;
	}
	Ref<Texture2D> tex = p->get_texture();
	Ref<Curve> curve = p->get_param_curve(CPUParticles2D::PARAM_SCALE);
	for (const Part &part : parts) {
		double s = part.scale;
		if (curve.is_valid()) {
			s *= curve->sample(part.age / part.life);
		}
		const Vector2 sz = tex_size * s;
		draw_set_transform(part.pos, part.angle, Vector2(1, 1));
		draw_texture_rect(tex, Rect2(-sz * 0.5, sz), false, part.color);
		drawn = true;
	}
	draw_set_transform(Vector2(), 0.0, Vector2(1, 1));
}

Array UPsCollide::dump_parts() const {
	Array out;
	for (const Part &p : parts) {
		Array e;
		e.push_back(p.pos);
		e.push_back(p.vel);
		e.push_back(p.age);
		e.push_back(p.life);
		e.push_back(p.scale);
		e.push_back(p.color);
		e.push_back(p.angle);
		out.push_back(e);
	}
	return out;
}

void UPsCollide::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			if (is_set_as_top_level()) {
				set_global_transform(Transform2D());
			}
			CPUParticles2D *p = _ps();
			if (p != nullptr && bool(p->get_meta("uplay", false))) {
				play();
			}
			set_process(true);
		} break;
		case NOTIFICATION_PROCESS: {
			_step(get_process_delta_time());
		} break;
		case NOTIFICATION_DRAW: {
			_draw();
		} break;
	}
}

void UPsCollide::_bind_methods() {
	ClassDB::bind_method(D_METHOD("setup", "particles"), &UPsCollide::setup);
	ClassDB::bind_method(D_METHOD("play"), &UPsCollide::play);
	ClassDB::bind_method(D_METHOD("stop"), &UPsCollide::stop);
	ClassDB::bind_method(D_METHOD("emit", "n"), &UPsCollide::emit);
	ClassDB::bind_method(D_METHOD("is_alive"), &UPsCollide::is_alive);
	ClassDB::bind_method(D_METHOD("part_count"), &UPsCollide::part_count);
	ClassDB::bind_method(D_METHOD("dump_parts"), &UPsCollide::dump_parts);
}
