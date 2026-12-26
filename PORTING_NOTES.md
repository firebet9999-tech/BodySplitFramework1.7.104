# Porting notes — Skyrim 1.7.x (e.g. 1.7.104)

The release DLL (0.5.0, build v49h77) was **built and tested on Skyrim SE 1.5.97 only**.
The project is already set up the CommonLibSSE-NG way (one DLL for SE + AE: `ENABLE_SKYRIM_SE ON`,
`ENABLE_SKYRIM_AE ON` in `plugin/CMakeLists.txt`), so most code is runtime-neutral.
Below is every runtime- or file-specific spot found in the source. Line numbers are for this package.

## 1. Toolchain
- CommonLibSSE-NG **3.7.0** was used. A 1.7.x port needs a CommonLib build and an
  **Address Library** that know the 1.7 runtime (IDs and any changed class layouts).
- The code reads class data through `GetRuntimeData()` (NG's SE/AE-aware accessors) in many places
  (`GeometrySplit.cpp`, `Splitter.cpp`, `UI.cpp`, `PDABridge.cpp`, `SceneUtil.cpp`, `FadeLock.cpp`).
  If 1.7 changed those layouts, the CommonLib fork must cover it — nothing to change in BSF itself.

## 2. Engine addresses (Address Library IDs, SE / AE pairs)
| File:line | What | Note |
|---|---|---|
| `Events.cpp:563-564` | Hit hook: `RELOCATION_ID(37673, 38627)` + call site `REL::Relocate(0x3C0, 0x4A8)` | **Check first.** The inner offset is per runtime. The code checks for an `E8` call there; if it is not found the hook is skipped and the log says `[DFRule] ProcessHit call site ...: opcode .. is not a call - hook NOT installed` — then what runs at each hit is lost: the swing probe that picks a midline (sagittal) cut and holds DF back for it; hits on corpses fall back to the plain hit event (`OnCorpseHitEvent`, less exact hit position). Re-find the call site in the 1.7 binary. |
| `PDABridge.cpp:723` | MessageBox queue `RELOCATION_ID(519819, 406362)` | PDA bridge (ending menu) |
| `PDABridge.cpp:730` | Remove-from-queue `RELOCATION_ID(51426, 52284)` | currently unused |

## 3. Virtual-table hooks (CommonLib `VTABLE_*`, follow the CommonLib build)
- `FadeLock.cpp:130` — `VTABLE_BSFadeNode[0]`
- `ModGuards.cpp:635` — `VTABLE_Character[3]` (IAnimationGraphManagerHolder)
- `SceneUtil.cpp:3460` — `VTABLE_BSTempEffectGeometryDecal[0]`
- If the vfunc **index** used in a hook moved in 1.7, the hook has to be updated (see each `write_vfunc` call next to these lines).

## 4. Patches into OTHER mods' DLLs (guarded by PE timestamp — skipped automatically on other builds)
These target the exact DLL builds of the author's setup. On a different build they turn themselves
off (logged), so the game keeps running, but the feature they protect is gone until re-derived.
- `ModGuards.cpp:27-33, 371-378` — Dismembering Framework 1.2.3 (stamp `0x68B39C35`) and
  Next-Gen Decapitations 1.4.3 (stamp `0x6916E2FA`): crash/conflict guards at fixed RVAs.
  A 1.7 setup uses different DF / NGD builds → find the same functions again and update stamps + RVAs.
- `Splitter.cpp:300-400` — CBPC `cbp.dll` 1.6.2 (stamp `0x6597EE16`, image `0x118000`): read-only access to
  its rest-pose maps (RVA `0x106510` / `0x106520`, `std::map` node offsets `0x10/0x19/0x20/0x28`).
- `Inflation.cpp:1147` — `OStrands_Fluid_Improved.dll`; `DBFLink.cpp:61` — Dynamic Bloodpool Framework API;
  `Events.cpp:1176` — `Precision.dll` API. These use the mods' own APIs/exports; check that the 1.7
  builds of those mods keep the same API versions.

## 5. Papyrus
- `papyrus/src/BSF_PDAHook.psc` is runtime-neutral. It is compiled against the small stubs in
  `papyrus/stubs` (signatures only). `NiOverride.psc` is not included — take it from RaceMenu.

## 6. What to test after porting (the areas that broke most often during development)
1. Horizontal and sagittal splits in combat (the hit hook of section 2).
2. Save → load (F5 / F9 and the Esc menu, not the console) with split corpses in the cell.
3. Looting / unequipping a split corpse (halves must not fly).
4. Player Death Aftermath scenes with a split player / follower, the stake ending, the sagittal join.
5. The log `Documents\My Games\Skyrim Special Edition\SKSE\BodySplitFramework.log` lists every guard
   that switched itself off — read it after the first start.

---

## 한국어 요약
- 배포 DLL은 **1.5.97에서만 빌드·시험**했습니다. 프로젝트는 이미 SE+AE 동시 지원 방식(CommonLibSSE-NG)이라 대부분의 코드는 런타임과 무관합니다.
- 1.7.x 이식에 필요한 것: 1.7을 지원하는 CommonLibSSE-NG와 Address Library.
- **가장 먼저 볼 곳:** `Events.cpp:563-564`의 타격 훅. 내부 호출 위치 오프셋(SE 0x3C0 / AE 0x4A8)이 런타임마다 다르고, 못 찾으면 훅이 빠지고(로그 `[DFRule] ... hook NOT installed`) 타격마다 도는 기능(세로 분할 판정과 그때 DF 절단 막기)이 빠지고, 시체 타격은 덜 정확한 일반 타격 이벤트로 처리됩니다.
- 다른 모드 DLL(DF, NGD, CBPC)에 거는 보호 패치는 PE 타임스탬프로 판별합니다. 빌드가 다르면 자동으로 꺼지고 로그에 남습니다. 다시 쓰려면 해당 빌드에서 주소를 다시 찾아야 합니다.
- 이식 후에는 6번 목록대로 시험하세요. 특히 저장·불러오기, 시체 루팅, PDA 장면입니다.
