# Bundled spdlog 1.14.1 built as a small static library (SPDLOG_COMPILED_LIB).
# Header-only spdlog pulls <windows.h> into every TU, which CommonLibSSE-NG forbids
# ("Windows API detected"), so it must be compiled like the vcpkg package is.
if(NOT TARGET spdlog::spdlog)
	get_filename_component(_SPD_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../spdlog" ABSOLUTE)
	add_library(seatsweat_spdlog STATIC
		"${_SPD_ROOT}/src/spdlog.cpp"
		"${_SPD_ROOT}/src/stdout_sinks.cpp"
		"${_SPD_ROOT}/src/color_sinks.cpp"
		"${_SPD_ROOT}/src/file_sinks.cpp"
		"${_SPD_ROOT}/src/async.cpp"
		"${_SPD_ROOT}/src/cfg.cpp"
		"${_SPD_ROOT}/src/bundled_fmtlib_format.cpp")
	target_include_directories(seatsweat_spdlog PUBLIC "$<BUILD_INTERFACE:${_SPD_ROOT}/include>")
	target_compile_definitions(seatsweat_spdlog PUBLIC SPDLOG_COMPILED_LIB)
	target_compile_features(seatsweat_spdlog PUBLIC cxx_std_17)
	if(MSVC)
		target_compile_options(seatsweat_spdlog PRIVATE /utf-8 /EHsc)
	endif()
	# CommonLib exports its targets for install(); our helper must be in the same export set
	install(TARGETS seatsweat_spdlog EXPORT CommonLibSSE-targets ARCHIVE DESTINATION lib)
	add_library(spdlog::spdlog ALIAS seatsweat_spdlog)
	set(spdlog_INCLUDE_DIRS "${_SPD_ROOT}/include")
endif()
set(spdlog_FOUND TRUE)
set(spdlog_VERSION 1.14.1)
