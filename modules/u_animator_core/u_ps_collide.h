/**************************************************************************/
/*  u_ps_collide.h                                                        */
/**************************************************************************/
/* EXP-0078 fork module (not upstream): native version of the game's      */
/* u_ps_collide.gd (Unity ParticleSystem Collision module, World + 2D),   */
/* line by line: same emission rules, same random call order, same ray    */
/* query and bounce / dampen response, same drawing. Idle frames (not     */
/* playing, no live particles) return early and skip the redraw.         */
/**************************************************************************/

#pragma once

#include "core/templates/local_vector.h"
#include "scene/2d/node_2d.h"

class CPUParticles2D;

class UPsCollide : public Node2D {
	GDCLASS(UPsCollide, Node2D);

	struct Part {
		Vector2 pos;
		Vector2 vel;
		double age = 0.0;
		double life = 1.0;
		double scale = 1.0;
		Color color;
		double angle = 0.0;
	};

	ObjectID ps_id;
	double bounce = 1.0;
	double dampen = 0.0;
	double radius_scale = 1.0;
	uint32_t mask = 0xFFFFFFFF;
	bool playing = false;
	double cycle_t = 0.0;
	int emitted = 0;
	int extra = 0;
	LocalVector<Part> parts;
	Vector2 tex_size = Vector2(64, 64);
	bool drawn = false;

	CPUParticles2D *_ps() const;
	void _step(double p_dt);
	void _emit_step(CPUParticles2D *p_ps, double p_dt);
	void _spawn(CPUParticles2D *p_ps);
	void _sim(CPUParticles2D *p_ps, double p_dt);
	double _size(CPUParticles2D *p_ps, const Part &p_part) const;
	void _draw();

protected:
	void _notification(int p_what);
	static void _bind_methods();

public:
	void setup(Node *p_ps);
	void play();
	void stop();
	void emit(int p_n);
	bool is_alive() const;
	int part_count() const { return parts.size(); }
	// Same layout as the script's _parts entries, for the self tests.
	Array dump_parts() const;
};
