@echo off
setlocal EnableExtensions
rem Local build helper for the unofficial Skyrim 1.7.104 port.
rem Requires Visual Studio 2022 C++ workload, CMake, vcpkg and the dependencies
rem listed in deps/README.txt. GitHub Actions performs these setup steps automatically.

set "ROOT=%~dp0"
if not defined VCPKG_ROOT (
  echo [ERROR] Set VCPKG_ROOT to your vcpkg folder first.
  exit /b 1
)
if not exist "%ROOT%deps\CommonLibSSE-NG\CMakeLists.txt" (
  echo [ERROR] Clone Zzyxz/CommonLibSSE-NG into deps\CommonLibSSE-NG.
  exit /b 1
)
if not exist "%ROOT%plugin\include\SKSEMenuFramework.h" (
  echo [ERROR] Place SKSEMenuFramework.h in plugin\include.
  exit /b 1
)

cmake -S "%ROOT%plugin" -B "%ROOT%build" -G "Visual Studio 17 2022" -A x64 -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static -DBSF_DEPS="%ROOT%deps" -DBSF_BUILD_OBODY_ADDON=ON
if errorlevel 1 exit /b 1
cmake --build "%ROOT%build" --config RelWithDebInfo --parallel 2
if errorlevel 1 exit /b 1

echo [OK] Check build\RelWithDebInfo for the generated DLLs.
exit /b 0
