Third-party build dependencies for the unofficial Skyrim 1.7.104 port
=====================================================================

The GitHub Actions workflow prepares these automatically:

  deps/CommonLibSSE-NG/       Zzyxz/CommonLibSSE-NG (MIT continuation with Address Library V5 / Skyrim 1.7 support)
  deps/SKSE-Menu-Framework-3/ QTR-Modding/SKSE-Menu-Framework-3 (SDK header source)

Native C++ dependencies are installed with vcpkg (x64-windows-static):
  spdlog
  directxtk
  rapidcsv

The workflow copies SKSEMenuFramework.h into plugin/include before CMake configuration.
For local builds, follow README_PORT_1.7.104_KO.md and install the same dependencies.

Do not replace the CommonLib dependency with the original CharmedBaryon 3.7.0 release:
that release predates Address Library V5 and does not support Skyrim 1.7.x.
