# BodySplit Framework (BSF) — source code, 0.5.0 build v49h77

SKSE plugin for Skyrim Special Edition. Built and tested on **1.5.97 only**.
This package is the exact source of the released DLL (0.5.0, build v49h77, 2026-12-26).

## Contents
```
plugin/
  CMakeLists.txt        project file (only change from the author's copy: dependency folder is now deps/ - see deps/README.txt)
  src/                  plugin source, 49 files - byte-identical to the release build
  addon_obody/          optional add-on DLL (random OBody NG bodies for the in-game tester) - not part of the release
  include/              put SKSEMenuFramework.h here (not included)
papyrus/
  src/BSF_PDAHook.psc   Player Death Aftermath bridge script (release: Scripts/BSF_PDAHook.pex)
  stubs/                signature-only stubs used to compile it (NiOverride.psc not included - take it from RaceMenu)
deps/                   third-party libraries go here - see deps/README.txt
build.bat               builds the DLL with Visual Studio 2022's CMake (installs nothing)
PORTING_NOTES.md        every runtime- / file-specific spot, for a 1.7.x port
LICENSE.txt             terms of use
```

## Build
1. Visual Studio 2022 or Build Tools 2022 with the C++ workload.
2. Fill `deps/` as described in `deps/README.txt`, and add `plugin/include/SKSEMenuFramework.h`.
3. Run `build.bat`. Output: `build/RelWithDebInfo/BodySplitFramework.dll`.
4. Optional Papyrus: set `PAPYRUS_COMPILER` and `SKYRIM_SCRIPTS_SRC` before `build.bat` (see the top of the file).

The meshes, textures, ESPs and INI are **not** in this package — they are in the release archive.
The offline tools that generated some meshes and `BodySplitFramework_Wounds.bin` are not included.

## Not included (third-party)
CommonLibSSE-NG, spdlog, rapidcsv, `SKSEMenuFramework.h`, RaceMenu's `NiOverride.psc`.
Get them from their authors.

---

# 한국어 안내

BodySplit Framework 0.5.0(빌드 v49h77) 배포 DLL을 만든 소스 그대로입니다. **1.5.97에서만 빌드·시험**했습니다.

**구성**
- `plugin/src`: 플러그인 소스 49개. 배포 빌드와 바이트 단위로 같습니다.
- `plugin/CMakeLists.txt`: 원본에서 의존성 폴더 경로만 `deps/`로 바꿨습니다.
- `plugin/addon_obody`: 선택용 애드온(게임 안 테스터용 OBody 랜덤 체형). 배포판에는 들어 있지 않습니다.
- `papyrus/`: PDA 연동 스크립트 소스와 컴파일용 stub. `NiOverride.psc`는 RaceMenu에서 가져와야 합니다.
- `build.bat`: DLL 빌드만 하고 게임·MO2 폴더에는 아무것도 복사하지 않습니다.
- `PORTING_NOTES.md`: 1.7.x 이식 때 확인할 곳 전체 목록입니다.

**빌드 방법**
1. Visual Studio 2022(또는 Build Tools 2022, C++ 워크로드)를 설치합니다.
2. `deps/README.txt`대로 라이브러리를 넣고, `plugin/include/`에 `SKSEMenuFramework.h`를 넣습니다.
3. `build.bat`를 실행하면 `build/RelWithDebInfo/BodySplitFramework.dll`이 나옵니다.

메쉬·텍스처·esp·INI는 이 소스 패키지에 없습니다. 배포 압축 파일에 들어 있습니다.
