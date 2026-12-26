#include "DFRule.h"

#include "Events.h"
#include "IniFile.h"
#include "Settings.h"

namespace BSF::DFRule
{
	namespace
	{
		struct WeapRule
		{
			bool canDismember{ false };
			float regularChance{ 0.0f };
			float powerChance{ 0.0f };
			float precision{ 25.0f };
			bool multiple{ false };
			bool ifHeavy{ false };
			bool ifBlocked{ false };
			std::string src;  // "GV" (DF's live MCM globals) / "INI" / "default"
		};

		struct GlobalRule
		{
			bool canBeDismembered{ true };
			bool canDismember{ true };
			bool ifFatal{ true };
			bool ifDead{ false };
			bool ifKillmove{ false };
		};

		// DF's MCM default file (and the user's MCM Helper save, if any) - only used when a global cannot be found
		const Ini& DefaultIni()
		{
			static const Ini ini("Data/MCM/Config/DismemberingFramework/settings.ini");
			return ini;
		}
		const Ini& UserIni()
		{
			static const Ini ini("Data/MCM/Settings/DismemberingFramework.ini");
			return ini;
		}

		// value of DF_<section>_<key>_GV, else the user MCM ini, else DF's default ini, else a_def
		float Value(const std::string& a_section, const std::string& a_key, float a_def, std::string* a_src = nullptr)
		{
			// globals: "DF_Cond_WeapType_OneHandSword_CanDismember_GV" <- ini [Cond_WeapType_OneHandSword] bCanDismember
			std::string gname = "DF_" + a_section + "_" + a_key.substr(1) + "_GV";
			if (auto* g = RE::TESForm::LookupByEditorID<RE::TESGlobal>(gname)) {
				if (a_src) {
					*a_src = "GV";
				}
				return g->value;
			}
			float v = a_def;
			const auto key = a_section + "." + a_key;
			if (UserIni().Loaded()) {
				float u = std::numeric_limits<float>::quiet_NaN();
				UserIni().Get(key, u);
				if (!std::isnan(u)) {
					if (a_src) {
						*a_src = "userINI";
					}
					return u;
				}
			}
			if (DefaultIni().Loaded()) {
				float d = std::numeric_limits<float>::quiet_NaN();
				DefaultIni().Get(key, d);
				if (!std::isnan(d)) {
					if (a_src) {
						*a_src = "INI";
					}
					return d;
				}
			}
			if (a_src) {
				*a_src = "default";
			}
			return v;
		}

		WeapRule Weap(const char* a_class)
		{
			const std::string sec = std::string("Cond_WeapType_") + a_class;
			WeapRule r;
			r.canDismember = Value(sec, "bCanDismember", 0.0f, &r.src) > 0.5f;
			r.regularChance = Value(sec, "fRegularAttackChance", 0.0f);
			r.powerChance = Value(sec, "fPowerAttackChance", r.regularChance);
			r.precision = Value(sec, "fPrecision", 25.0f);
			r.multiple = Value(sec, "bMultiple", 0.0f) > 0.5f;
			r.ifHeavy = Value(sec, "bIfHeavy", 0.0f) > 0.5f;
			r.ifBlocked = Value(sec, "bIfBlocked", 0.0f) > 0.5f;
			return r;
		}

		GlobalRule Glob(const char* a_who)
		{
			const std::string sec = std::string("Cond_Global_") + a_who;
			GlobalRule r;
			r.canBeDismembered = Value(sec, "bCanBeDismembered", 1.0f) > 0.5f;
			r.canDismember = Value(sec, "bCanDismember", 1.0f) > 0.5f;
			r.ifFatal = Value(sec, "bCanDismember_IfFatal", 1.0f) > 0.5f;
			r.ifDead = Value(sec, "bCanDismember_IfDead", 0.0f) > 0.5f;
			r.ifKillmove = Value(sec, "bCanDismember_IfKillmove", 0.0f) > 0.5f;
			return r;
		}

		bool IsNpcRace(RE::Actor* a_actor)
		{
			auto* race = a_actor ? a_actor->GetRace() : nullptr;
			static auto* npcKw = RE::TESForm::LookupByID<RE::BGSKeyword>(0x00013794);  // ActorTypeNPC
			return race && npcKw && race->HasKeyword(npcKw);
		}

		const char* Who(RE::Actor* a_actor)
		{
			if (a_actor && a_actor->IsPlayerRef()) {
				return "Player";
			}
			return IsNpcRace(a_actor) ? "NPC" : "Other";
		}

		bool WearsHeavy(RE::Actor* a_victim)
		{
			auto* body = a_victim->GetWornArmor(RE::BGSBipedObjectForm::BipedObjectSlot::kBody);
			return body && body->IsHeavyArmor();
		}

		RE::NiAVObject* Node(RE::Actor* a_actor, const std::string& a_name)
		{
			auto* root = a_actor->Get3D(false);
			return root ? root->GetObjectByName(a_name) : nullptr;
		}
	}

	const char* WeaponClass(RE::Actor* a_attacker, RE::TESObjectWEAP* a_weapon)
	{
		if (!a_weapon || a_weapon->GetWeaponType() == RE::WEAPON_TYPE::kHandToHandMelee) {
			return IsNpcRace(a_attacker) || !a_attacker ? "HandToHand" : "Beast";
		}
		switch (a_weapon->GetWeaponType()) {
		case RE::WEAPON_TYPE::kOneHandSword:
			return "OneHandSword";
		case RE::WEAPON_TYPE::kOneHandDagger:
			return "Dagger";
		case RE::WEAPON_TYPE::kOneHandAxe:
			return "OneHandAxe";
		case RE::WEAPON_TYPE::kOneHandMace:
			return "OneHandMace";
		case RE::WEAPON_TYPE::kTwoHandSword:
			return "TwoHandSword";
		case RE::WEAPON_TYPE::kTwoHandAxe:
			{
				// warhammers share the animation type with battleaxes; DF's MCM has its own "TwoHandMace" class for them
				static auto* hammer = RE::TESForm::LookupByID<RE::BGSKeyword>(0x0006D930);  // WeapTypeWarhammer
				return hammer && a_weapon->HasKeyword(hammer) ? "TwoHandMace" : "TwoHandAxe";
			}
		case RE::WEAPON_TYPE::kBow:
		case RE::WEAPON_TYPE::kCrossbow:
			return "Ranged";
		default:
			return "Other";
		}
	}

	bool IsNpcVictim(RE::Actor* a_actor) { return IsNpcRace(a_actor); }

	Result Evaluate(RE::Actor* a_victim, RE::Actor* a_attacker, RE::TESObjectWEAP* a_weapon, const RE::NiPoint3* a_hitPos, bool a_power,
		bool a_blocked, std::mt19937& a_rng, bool a_dead)
	{
		Result res;
		auto& cfg = Settings::Get();
		const char* wclass = WeaponClass(a_attacker, a_weapon);
		const auto vRule = Glob(Who(a_victim));
		const auto aRule = Glob(Who(a_attacker));
		const auto w = Weap(wclass);
		std::string& s = res.why;
		s = std::format("weapon '{}' class {} [{}] can={} reg={:.2f} pow={:.2f} prec={:.0f} multi={} | attacker {} victim {} power={} blocked={}",
			a_weapon ? a_weapon->GetName() : "-", wclass, w.src, w.canDismember, w.regularChance, w.powerChance, w.precision, w.multiple,
			Who(a_attacker), Who(a_victim), a_power, a_blocked);

		auto fail = [&](const char* a_reason) {
			s += std::format(" -> NO ({})", a_reason);
			return res;
		};
		if (!vRule.canBeDismembered) {
			return fail("victim class cannot be dismembered");
		}
		if (!aRule.canDismember) {
			return fail("attacker class cannot dismember");
		}
		if (a_dead) {
			// [v0.9 11/28] hitting a corpse (user: "attacking a dead NPC never splits it") - DF's IfDead rule
			s += " | corpse hit";
			if (!aRule.ifDead) {
				return fail("corpse hit (attacker class IfDead off)");
			}
		} else if (!aRule.ifFatal) {
			return fail("attacker class: not on fatal hits");
		}
		if ((a_attacker && a_attacker->IsInKillMove()) || a_victim->IsInKillMove()) {
			if (!aRule.ifKillmove) {
				return fail("killmove (IfKillmove off)");
			}
		}
		if (!w.canDismember) {
			return fail("weapon class cannot dismember");
		}
		if (a_blocked && !w.ifBlocked) {
			return fail("blocked hit (IfBlocked off)");
		}
		if (WearsHeavy(a_victim) && !w.ifHeavy) {
			return fail("victim in heavy armor (IfHeavy off)");
		}
		if (!a_hitPos) {
			return fail("no hit position");
		}
		const RE::NiPoint3 hp = *a_hitPos;
		const RE::NiPoint3 vpos = a_victim->GetPosition();
		const float fromVictim = hp.GetDistance(vpos);
		s += std::format(" | hitPos ({:.0f},{:.0f},{:.0f}) = victim+({:.0f},{:.0f},{:.0f}) d{:.0f}", hp.x, hp.y, hp.z, hp.x - vpos.x,
			hp.y - vpos.y, hp.z - vpos.z, fromVictim);
		if ((hp.x == 0.0f && hp.y == 0.0f && hp.z == 0.0f) || fromVictim > 300.0f) {
			return fail("hitPosition invalid");
		}

		// distance competition as DF's ValidActorNodes, with the torso as one more limb.
		// [+ 11/28] the torso is measured to the spine LINE (Spine -> Spine1 -> Spine2), not to its three joint points, and has
		// its own radius (DF fPrecision x fDfTorsoPrecisionMult): DF's 25 units fit thin limbs, but the spine runs along the BACK
		// of the torso - a belly or chest hit is 15-30 units from it. A limb node nearer than the torso still wins (DF cuts it).
		struct Cand
		{
			std::string name;
			float dist;
			bool torso;
			float radius;
		};
		std::vector<Cand> all;
		const float prec = w.precision * cfg.dfPrecisionMult;
		const float torsoPrec = prec * cfg.dfTorsoPrecisionMult;
		for (auto& n : cfg.dfLimbNodes) {
			if (auto* node = Node(a_victim, n)) {
				all.push_back({ n, hp.GetDistance(node->world.translate), false, prec });
			}
		}
		{
			std::vector<RE::NiPoint3> spine;
			for (auto& n : cfg.torsoNodes) {
				if (auto* node = Node(a_victim, n)) {
					spine.push_back(node->world.translate);
				}
			}
			float best = 1e9f;
			auto segDist = [](const RE::NiPoint3& p, const RE::NiPoint3& a, const RE::NiPoint3& b) {
				const RE::NiPoint3 ab = b - a;
				const float l2 = ab.Dot(ab);
				const float t = l2 > 0.0001f ? std::clamp((p - a).Dot(ab) / l2, 0.0f, 1.0f) : 0.0f;
				return p.GetDistance(a + ab * t);
			};
			if (spine.size() == 1) {
				best = hp.GetDistance(spine[0]);
			}
			for (std::size_t i = 1; i < spine.size(); ++i) {
				best = std::min(best, segDist(hp, spine[i - 1], spine[i]));
			}
			// [fix 11/28 battle 3] only a hit at TORSO HEIGHT counts: a knee-high two-handed hit (calf 9, spine line 37) split the
			// torso through DF's bMultiple. The hit is projected on the spine axis (Spine -> Spine2): from 15 units below Spine
			// (lower belly) to 8 above Spine2 (chest). Legs and head are outside.
			if (spine.size() >= 2) {
				const RE::NiPoint3 a = spine.front(), b = spine.back();
				const RE::NiPoint3 ab = b - a;
				const float len = ab.Length();
				const float along = len > 0.01f ? (hp - a).Dot(ab) / len : 0.0f;
				const bool atTorso = along >= -cfg.dfTorsoBelow && along <= len + cfg.dfTorsoAbove;
				s += std::format(" | spine axis {:.0f} of 0..{:.0f}{}", along, len, atTorso ? "" : " (outside torso height)");
				if (atTorso) {
					all.push_back({ "torso(spine line)", best, true, torsoPrec });
				}
			} else if (!spine.empty()) {
				all.push_back({ "torso(spine line)", best, true, torsoPrec });
			}
		}
		std::sort(all.begin(), all.end(), [](const Cand& a, const Cand& b) { return a.dist < b.dist; });
		s += std::format(" | radius limb {:.0f} torso {:.0f} | nodes:", prec, torsoPrec);
		for (auto& c : all) {
			s += std::format(" {}{}={:.0f}{}", c.torso ? "*" : "", c.name, c.dist, c.dist <= c.radius ? "(in)" : "");
		}
		std::vector<const Cand*> cands;
		for (auto& c : all) {
			if (c.dist <= c.radius) {
				cands.push_back(&c);
			}
		}
		if (cands.empty()) {
			return fail("no limb / torso within reach");
		}
		// [v0.8 11/28] DF's bMultiple (verified in DF's ValidActorNodes: every node within fPrecision is cut, else only the
		// nearest) is used for the torso with EVERY weapon class (Trigger.bDfTorsoMulti): the torso joins whenever it is in
		// reach, even when a limb is nearer. Guard against the "one hit cuts everything" effect: when a limb node lies within
		// fDfDirectHit units of the hit, the blow landed ON that limb and the torso stays whole (replay of 13 logged arena hits:
		// DF multi as is = 9 torso splits incl. knee / forearm hits, with the guard = 6 and none of those).
		const Cand* torsoC = nullptr;
		const Cand* nearestLimb = nullptr;
		for (auto* c : cands) {
			if (c->torso) {
				torsoC = torsoC ? torsoC : c;
			} else if (!nearestLimb) {
				nearestLimb = c;
			}
		}
		bool torsoWins = false;
		std::string how;
		if (!torsoC) {
			torsoWins = false;
		} else if (cands.front()->torso) {
			torsoWins = true;
			how = "torso nearest";
		} else if (w.multiple || cfg.dfTorsoMulti) {
			const float limbD = nearestLimb ? nearestLimb->dist : 1e9f;
			torsoWins = limbD > cfg.dfDirectHit;
			how = std::format("multi{} (nearest limb {:.0f} {} direct-hit {:.0f})", w.multiple ? "" : "[torso]", limbD, torsoWins ? ">" : "<=",
				cfg.dfDirectHit);
			// [v49h49g] user 12/18 23:42 "절단이 안먹혔는데" -> 23:49 chose "칼 궤적 검사": four horizontal greatsword power blows at chest
			// height (23:37:26-23:39:14) met the player's LEFT FOREARM first - the arm held in front of the chest (3-5 u from Precision's
			// contact, spine line 29-32 u, in reach) - and the 11/28 guard above (a limb within fDfDirectHit = the blow landed on that
			// limb) kept the trunk whole every time. That guard was made for blows that END on a knee or a forearm held out to the side.
			// An arm in front of the chest does not stop a two-handed blade: when the blow was measured HORIZONTAL and the limb is an arm,
			// what the blade sweeps from the contact is followed: fDfBladeReach u on along the swing, the blade lying out from the attacker
			// through the contact (fDfBladeTip u beyond it toward the tip, 15 u toward the hilt); if that comes within fDfBladeTorsoRadius
			// u of the spine line (across, at any height of the trunk) the blade went through the arm into the trunk.
			// An arm out to the side (the blade's way leads away from the trunk) stays an arm hit (DF's).
			RE::NiPoint3 bv{};
			const std::string& ln = nearestLimb ? nearestLimb->name : std::string();
			const bool arm = ln.find("Forearm") != std::string::npos || ln.find("UpperArm") != std::string::npos || ln.find("Hand") != std::string::npos;
			if (!torsoWins && torsoC && arm && cfg.dfBladeThroughArm) {
				RE::NiPoint3 d{};
				if (SwingProbe::PeekBlade(a_victim->GetFormID(), bv) && std::hypot(bv.x, bv.y) > 1.0f) {
					d = RE::NiPoint3(bv.x, bv.y, 0.0f) / std::hypot(bv.x, bv.y);
					std::vector<RE::NiPoint3> sp;
					for (auto& n : cfg.torsoNodes) {
						if (auto* node = Node(a_victim, n)) {
							sp.push_back(node->world.translate);
						}
					}
					// the blade itself lies along the line from the attacker out through the contact (a horizontal blow is an arc round
					// the attacker): its part beyond the contact (toward the tip) and a little toward the hilt sweep on with the contact
					RE::NiPoint3 ax{};
					if (a_attacker) {
						const RE::NiPoint3 ap = a_attacker->GetPosition();
						const float rl = std::hypot(hp.x - ap.x, hp.y - ap.y);
						if (rl > 1.0f) {
							ax = RE::NiPoint3((hp.x - ap.x) / rl, (hp.y - ap.y) / rl, 0.0f);
						}
					}
					float bestXY = 1e9f, bestT = 0.0f, bestS = 0.0f;
					const float reach = std::clamp(cfg.dfBladeReach, 5.0f, 150.0f);
					const float tip = ax.Length() > 0.5f ? std::clamp(cfg.dfBladeTip, 0.0f, 120.0f) : 0.0f;
					const float hilt = ax.Length() > 0.5f ? 15.0f : 0.0f;
					for (float t = 0.0f; t <= reach && !sp.empty(); t += 2.0f) {
						for (float sa = -hilt; sa <= tip; sa += 2.0f) {
							const RE::NiPoint3 q = hp + d * t + ax * sa;
							for (std::size_t i = 0; i < sp.size(); ++i) {
								RE::NiPoint3 c = sp[i];
								if (i + 1 < sp.size()) {
									const RE::NiPoint3 ab = sp[i + 1] - sp[i];
									const float l2 = ab.Dot(ab);
									const float u = l2 > 0.0001f ? std::clamp((q - sp[i]).Dot(ab) / l2, 0.0f, 1.0f) : 0.0f;
									c = sp[i] + ab * u;
								}
								const float dxy = std::hypot(q.x - c.x, q.y - c.y);
								if (dxy < bestXY) {
									bestXY = dxy;
									bestT = t;
									bestS = sa;
								}
							}
						}
					}
					if (bestXY <= cfg.dfBladeTorsoRadius) {
						torsoWins = true;
						how += std::format(" | blade on through the arm: swing ({:.2f},{:.2f}), blade out ({:.2f},{:.2f}) - its sweep passes {:.0f} u from the spine line "
							"({:.0f} u on, {:+.0f} u along the blade) <= {:.0f} -> into the trunk", d.x, d.y, ax.x, ax.y, bestXY, bestT, bestS, cfg.dfBladeTorsoRadius);
					} else {
						how += std::format(" | blade sweep: swing ({:.2f},{:.2f}), blade out ({:.2f},{:.2f}) - closest {:.0f} u from the spine line ({:.0f} u on, {:+.0f} u "
							"along the blade) > {:.0f} - it ends on the arm", d.x, d.y, ax.x, ax.y, bestXY, bestT, bestS, cfg.dfBladeTorsoRadius);
					}
				} else {
					how += " | blade direction not measured (no horizontal swing on record)";
				}
			}
		}
		if (!torsoWins) {
			if (!how.empty()) {
				return fail(std::format("blow landed on '{}' ({}) ", nearestLimb ? nearestLimb->name : "?", how).c_str());
			}
			return fail(std::format("nearest limb is '{}' (DF's)", cands.front()->name).c_str());
		}
		s += " | " + how;
		const float chance = std::clamp((a_power ? w.powerChance : w.regularChance) * cfg.dfChanceMult * cfg.dfTorsoChanceMult, 0.0f, 1.0f);
		std::uniform_real_distribution<float> roll(0.0f, 1.0f);
		const float r = roll(a_rng);
		s += std::format(" | chance {:.2f} roll {:.2f}", chance, r);
		if (r >= chance) {
			return fail("chance roll failed");
		}
		res.split = true;
		s += " -> SPLIT";
		return res;
	}

	void LogConfig()
	{
		std::string line;
		for (const char* c : { "OneHandSword", "OneHandAxe", "OneHandMace", "Dagger", "TwoHandSword", "TwoHandAxe", "TwoHandMace", "HandToHand", "Beast" }) {
			const auto w = Weap(c);
			line += std::format(" {}[{}] can={} {:.2f}/{:.2f} prec={:.0f} multi={} heavy={} blocked={};", c, w.src, w.canDismember ? 1 : 0,
				w.regularChance, w.powerChance, w.precision, w.multiple ? 1 : 0, w.ifHeavy ? 1 : 0, w.ifBlocked ? 1 : 0);
		}
		logger::info("[DFRule] weapon rules:{}", line);  // line is a std::string
		for (const char* who : { "Player", "NPC", "Other" }) {
			const auto g = Glob(who);
			logger::info("[DFRule] {}: canBeDismembered={} canDismember={} ifFatal={} ifDead={} ifKillmove={}", who, g.canBeDismembered,
				g.canDismember, g.ifFatal, g.ifDead, g.ifKillmove);
		}
		const auto& cfg = Settings::Get();
		auto join = [](const std::vector<std::string>& v) {
			std::string o;
			for (auto& x : v) {
				o += (o.empty() ? "" : ", ") + x;
			}
			return o;
		};
		const std::string msg = std::format("[DFRule] enabled={} torso nodes [{}] limb nodes [{}] precision x{:.2f} (torso x{:.2f}) chance x{:.2f} (torso x{:.2f}) (ini default {} user {})",
			cfg.dfRules, join(cfg.torsoNodes), join(cfg.dfLimbNodes), cfg.dfPrecisionMult, cfg.dfTorsoPrecisionMult, cfg.dfChanceMult, cfg.dfTorsoChanceMult, DefaultIni().Loaded(), UserIni().Loaded());
		logger::info("{}", msg);
	}
}
