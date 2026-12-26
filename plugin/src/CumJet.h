#pragma once
// [12/05 v43g] user 22:33: 3D CumFX (Nexus 200359, 0.5.0) streams from the body openings of a FILL HER UP-filled split body.
// What the mod gives (its DLL read: exports SKSEPlugin_Load / Query / Version only, no Papyrus natives of its own, no messaging
// API for other plugins - it listens to OStim's 'ostim_actor_orgasm' and SexLab's orgasm counters and shoots from a man's TNG
// genital 'NPC Genitals06'): no way to aim ITS shot from a mouth, a vagina or a cut face. So the jet is ours, made of 3D
// CumFX's own rope: meshes\3DCumFX\lf_goo_tube.nif (a tube skinned to 24 bones LFGoo00..23, bind 0.01 u apart along -z, radius
// 0.05) with its goo material (textures\3DCumFX\goo_*). Each spurt = one rope whose 24 bones ride a chain of ballistic drops
// shot from the opening; it lands on the floor under it and fades. Runs only when 3D CumFX is installed (its DLL and its rope).
namespace BSF::CumJet
{
	struct Pulse
	{
		float delay{ 0.0f };    // s from the job's start
		float on{ 0.3f };       // s the opening gushes
		float speed{ 60.0f };   // u/s at its start (falls through the gush)
		float radius{ 0.2f };   // u, the stream's half thickness at its fullest
	};

	bool Available(std::string* a_why = nullptr);
	// a_bone: a node of the actor's skeleton the opening rides on; a_local / a_dir: the opening and its outward direction in
	// that node's frame. a_sync: jobs started with the same group within 1.5 s share one start time (both halves of a midline cut)
	void Emit(RE::Actor* a_actor, RE::NiAVObject* a_bone, const RE::NiPoint3& a_local, const RE::NiPoint3& a_dir, std::vector<Pulse> a_pulses,
		const std::string& a_what, int a_syncGroup = 0);
	void Tick(float a_dt);
	void ClearAll();
	// [v46b] before a save is loaded: the ropes off the actors' 3D and every reference to it dropped (the load removes the markers)
	int ReleaseForLoad();
	std::size_t JobCount();   // [v49h44] jobs still riding an actor's 3D (keeps the tick running)
	std::string Status();
	// the horizontal cut: the gush pattern of one opening for its FILL HER UP fraction (pulses, pauses, its own thickness)
	std::vector<Pulse> GushPattern(float a_frac, float a_radius, float a_speed, float a_firstDelay);
}
