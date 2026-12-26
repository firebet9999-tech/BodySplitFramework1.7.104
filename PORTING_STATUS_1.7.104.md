# BodySplit Framework 0.5.0 -> Skyrim 1.7.104 port status

This is an **unofficial port preparation branch**, not a verified in-game release.

## Confirmed from the supplied source package
- Source release: 0.5.0 / build v49h77; original README says tested only on Skyrim 1.5.97.
- CommonLibSSE-NG 3.7.0 was the original build dependency.
- `Events.cpp` uses the `RELOCATION_ID(37673, 38627)` owner and a hard-coded `REL::Relocate(0x3C0, 0x4A8)` callsite offset for the ProcessHit hook.
- The source package's own PORTING_NOTES explicitly says this callsite must be re-found on 1.7 before the hit hook can be trusted.
- The package also contains fixed-vtable-index hooks and PE-stamp/RVA patches for specific versions of Dismembering Framework, Next-Gen Decapitations and CBPC. Those are separate runtime/mod-build compatibility checks.

## Build-system changes in this branch
- CMake now uses an external CommonLibSSE-NG checkout and vcpkg-provided spdlog, DirectXTK and rapidcsv.
- GitHub Actions checks out the MIT-licensed Zzyxz CommonLibSSE-NG continuation, which documents Address Library V5 and Skyrim 1.7 support.
- GitHub Actions obtains `SKSEMenuFramework.h` from the upstream SDK repository and builds the core and optional OBody add-on.
- The workflow uploads DLL/PDB artifacts for compile validation.

## Not yet verified; do not treat the CI artifact as a safe gameplay release
1. The `Events.cpp` ProcessHit callsite offset `0x4A8` is not verified against SkyrimSE.exe 1.7.104.0. The original source explicitly warns that this can disable or misdirect the hit hook. It must be re-derived from the exact 1.7.104 executable before distributing a gameplay build.
2. Vtable slots in `FadeLock.cpp`, `ModGuards.cpp` and `SceneUtil.cpp` need runtime validation against 1.7.104.
3. Fixed-RVA integrations for Dismembering Framework, Next-Gen Decapitations and CBPC remain valid only for the exact DLL builds and PE timestamps recorded in the original source. They should stay guarded unless the installed mod binaries are re-analysed.
4. Runtime layout use through `GetRuntimeData()` must be checked against the selected CommonLib fork and 1.7.104.
5. Save/load, combat splitting, corpse looting, PDA scenes and interaction with other SKSE plugins require in-game tests.

## Required next input for the 1.7.104 reverse-engineering pass
Provide the exact `SkyrimSE.exe` 1.7.104.0 (or a Ghidra/IDA disassembly of the function identified by Address Library ID 38627 including the call instruction around the former offset). The executable hash should match the user's installed build. Also provide the exact installed DLL versions of Dismembering Framework, Next-Gen Decapitations and CBPC if their integrations are to be re-enabled.
