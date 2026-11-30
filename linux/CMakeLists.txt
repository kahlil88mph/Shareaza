# Native Linux build of the Shareaza engine (feasibility spike).
#
# Builds the parts of the engine ported so far against a small Win32/MFC
# compatibility layer (compat/), plus tests. The Windows build (vc143/*.sln)
# is unaffected.
#
#   cmake -S linux -B build-linux -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang
#   cmake --build build-linux && ctest --test-dir build-linux

cmake_minimum_required(VERSION 3.20)
project(shareaza-linux CXX C)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

get_filename_component(SHAREAZA_SRC "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# Warnings MSVC code trips on GCC that are noise, not bugs.
set(SHAREAZA_COMPAT_WARNINGS -Wno-unknown-pragmas -Wno-multichar -Wno-ignored-pragmas -Wno-register)

# --- compat: Win32/MFC subset on POSIX --------------------------------------
add_library(shareaza-compat STATIC
	compat/src/windows.cpp
	compat/src/cstring.cpp
	compat/src/afxfile.cpp
	compat/src/handles.cpp
	compat/src/ole.cpp
	compat/src/winsock.cpp
)
target_include_directories(shareaza-compat PUBLIC compat/include)
target_compile_options(shareaza-compat PUBLIC ${SHAREAZA_COMPAT_WARNINGS}
	$<$<CXX_COMPILER_ID:Clang>:-fms-extensions -Wno-microsoft>)
find_package(PkgConfig REQUIRED)
pkg_check_modules(IDN2 REQUIRED IMPORTED_TARGET libidn2)
target_link_libraries(shareaza-compat PUBLIC pthread PkgConfig::IDN2)

# --- HashLib: SHA1, MD4, MD5, Tiger tree, eD2k (portable C++ paths, no asm) --
add_library(hashlib STATIC
	${SHAREAZA_SRC}/HashLib/ED2K.cpp
	${SHAREAZA_SRC}/HashLib/MD4.cpp
	${SHAREAZA_SRC}/HashLib/MD5.cpp
	${SHAREAZA_SRC}/HashLib/SHA.cpp
	${SHAREAZA_SRC}/HashLib/TigerTree.cpp
)
# compat/hashlib forwards "StdAfx.h" to HashLib's stdafx.h (case-sensitive filesystem)
target_include_directories(hashlib PRIVATE compat/hashlib PUBLIC ${SHAREAZA_SRC}/HashLib)
target_compile_definitions(hashlib PRIVATE HASHLIB_EXPORTS)
target_link_libraries(hashlib PUBLIC shareaza-compat)

# --- miniupnpc (bundled, as the Windows build uses it) ----------------------
set(MINIUPNPC ${SHAREAZA_SRC}/MiniUPnPc/miniupnpc)
add_library(miniupnpc STATIC
	${MINIUPNPC}/src/addr_is_reserved.c ${MINIUPNPC}/src/connecthostport.c
	${MINIUPNPC}/src/igd_desc_parse.c ${MINIUPNPC}/src/minisoap.c ${MINIUPNPC}/src/minissdpc.c
	${MINIUPNPC}/src/miniupnpc.c ${MINIUPNPC}/src/miniwget.c ${MINIUPNPC}/src/minixml.c
	${MINIUPNPC}/src/portlistingparse.c ${MINIUPNPC}/src/receivedata.c ${MINIUPNPC}/src/upnpcommands.c
	${MINIUPNPC}/src/upnpdev.c ${MINIUPNPC}/src/upnperrors.c ${MINIUPNPC}/src/upnpreplyparse.c)
# miniupnpcstrings.h (OS and version strings) is the Windows build's
target_include_directories(miniupnpc PRIVATE ${SHAREAZA_SRC}/MiniUPnPc ${MINIUPNPC}/include)
target_compile_definitions(miniupnpc PUBLIC MINIUPNP_STATICLIB PRIVATE _DEFAULT_SOURCE)

# --- engine: shareaza/ minus the Windows-only files ---------------------------
find_package(ZLIB REQUIRED)
find_package(BZip2 REQUIRED)
find_package(CURL REQUIRED)
find_package(OpenSSL 3.2 REQUIRED)
pkg_check_modules(SQLITE3 REQUIRED IMPORTED_TARGET sqlite3)

# The files the Linux build leaves out are listed in engine/windows-only.txt
# (shared with tools/syntax-check.py).
file(STRINGS engine/windows-only.txt WINDOWS_ONLY REGEX "^[^#].*")
list(JOIN WINDOWS_ONLY "|" WINDOWS_ONLY)
file(GLOB ENGINE_ALL CONFIGURE_DEPENDS RELATIVE ${SHAREAZA_SRC}/shareaza ${SHAREAZA_SRC}/shareaza/*.cpp)
set(ENGINE_SOURCES "")
foreach(f ${ENGINE_ALL})
	if(NOT f MATCHES "^(${WINDOWS_ONLY})")
		list(APPEND ENGINE_SOURCES ${SHAREAZA_SRC}/shareaza/${f})
	endif()
endforeach()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/engine/windows-only.txt)
list(APPEND ENGINE_SOURCES
	${SHAREAZA_SRC}/shareaza/Hashes/HashDescriptors.cpp
	${SHAREAZA_SRC}/shareaza/Hashes/HashStringConversion.cpp)
# The Linux host: CShareazaApp and the pieces that stand in for Windows ones
file(GLOB HOST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/engine/*.cpp)
list(APPEND ENGINE_SOURCES ${HOST_SOURCES})

# ShareazaOM.h and its IIDs from Shareaza.idl (MIDL does this on Windows).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(OM_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(MAKE_DIRECTORY ${OM_DIR})
add_custom_command(
	OUTPUT ${OM_DIR}/ShareazaOM.h ${OM_DIR}/ShareazaOM_i.cpp
	COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/idl2h.py
		${SHAREAZA_SRC}/shareaza/Shareaza.idl ${OM_DIR}/ShareazaOM.h ${OM_DIR}/ShareazaOM_i.cpp
	DEPENDS ${SHAREAZA_SRC}/shareaza/Shareaza.idl ${CMAKE_CURRENT_SOURCE_DIR}/tools/idl2h.py
	COMMENT "Generating ShareazaOM.h from Shareaza.idl")
list(APPEND ENGINE_SOURCES ${OM_DIR}/ShareazaOM_i.cpp)

# The string table and the HTML, XSL, GZIP and PNG resources from Shareaza.rc
# (rc.exe links them into Shareaza.exe on Windows).
add_custom_command(
	OUTPUT ${OM_DIR}/Resources.cpp
	COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/rc2res.py
		${SHAREAZA_SRC}/shareaza ${OM_DIR}/Resources.cpp --depfile ${OM_DIR}/Resources.d
	DEPFILE ${OM_DIR}/Resources.d
	DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tools/rc2res.py
	COMMENT "Generating the resources from Shareaza.rc")
list(APPEND ENGINE_SOURCES ${OM_DIR}/Resources.cpp)

# Images, audio, video and archives from native libraries (linux/media), for
# what the Windows build's image and metadata plugins do. Plain C++, kept
# apart from the compatibility layer's headers.
pkg_check_modules(MEDIA REQUIRED IMPORTED_TARGET libjpeg libpng libwebp libtiff-4
	libavformat libavcodec libavutil libswscale libarchive)
find_package(GIF REQUIRED)
file(GLOB MEDIA_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/media/*.cpp)
add_library(shareaza-media STATIC ${MEDIA_SOURCES})
target_compile_features(shareaza-media PUBLIC cxx_std_17)
target_link_libraries(shareaza-media PUBLIC PkgConfig::MEDIA GIF::GIF)

add_library(shareaza-engine STATIC ${ENGINE_SOURCES})
target_include_directories(shareaza-engine PUBLIC ${OM_DIR})
target_include_directories(shareaza-engine PUBLIC ${SHAREAZA_SRC}/shareaza)
target_include_directories(shareaza-engine PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/engine)
target_compile_definitions(shareaza-engine PUBLIC NDEBUG)
# The engine was written for MSVC, which parses templates late (no two-phase
# lookup). Clang can do the same, which avoids rewriting hundreds of
# dependent-base lookups; GCC cannot, so the engine needs Clang.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
	message(FATAL_ERROR "The engine needs Clang: cmake -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang")
endif()
target_compile_options(shareaza-engine PUBLIC -fdelayed-template-parsing -fms-extensions
	-Wno-deprecated-declarations -Wno-microsoft -Wno-invalid-token-paste -Wno-writable-strings
	-Wno-invalid-offsetof	# MFC's interface maps use offsetof on non-standard-layout classes, as on Windows
	-fno-operator-names	# and, or, xor are names, as for MSVC (dht.c has a variable named xor)
	# The engine calls members through NULL pointers that check this == NULL
	# (CXMLElement, CPacket, CBENode, the transfers...), which MSVC keeps.
	# Clang folds those checks away at -O1 and above unless told not to.
	-fno-delete-null-pointer-checks)
target_link_libraries(shareaza-engine PUBLIC hashlib shareaza-compat miniupnpc ZLIB::ZLIB BZip2::BZip2
	CURL::libcurl PkgConfig::SQLITE3 OpenSSL::SSL OpenSSL::Crypto shareaza-media)

# --- the engine as a program ---------------------------------------------
add_executable(shareaza-daemon daemon/main.cpp)
target_link_libraries(shareaza-daemon PRIVATE shareaza-engine)

# The program folder's data beside the daemon, laid out as the Windows
# installer lays out {app}: Schemas, Data, and Remote (Remote/Common and the
# English pages, Remote/en, in one folder). The daemon finds it there
# without SHAREAZA_DATA_DIR.
add_custom_target(shareaza-data ALL
	COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${SHAREAZA_SRC}/Schemas ${CMAKE_CURRENT_BINARY_DIR}/Schemas
	COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${SHAREAZA_SRC}/Data ${CMAKE_CURRENT_BINARY_DIR}/Data
	COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${SHAREAZA_SRC}/Remote/Common ${CMAKE_CURRENT_BINARY_DIR}/Remote
	COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${SHAREAZA_SRC}/Remote/en ${CMAKE_CURRENT_BINARY_DIR}/Remote
	COMMENT "Staging Schemas, Data and Remote beside shareaza-daemon")

# --- tests ------------------------------------------------------------------
enable_testing()

add_executable(test-compat tests/test_compat.cpp)
target_link_libraries(test-compat PRIVATE shareaza-compat)
add_test(NAME compat COMMAND test-compat)

add_executable(test-winsock tests/test_winsock.cpp)
target_link_libraries(test-winsock PRIVATE shareaza-compat)
add_test(NAME winsock COMMAND test-winsock)

add_executable(test-files tests/test_files.cpp)
target_link_libraries(test-files PRIVATE shareaza-compat)
add_test(NAME files COMMAND test-files)

add_executable(test-afx tests/test_afx.cpp)
target_link_libraries(test-afx PRIVATE shareaza-compat)
add_test(NAME afx COMMAND test-afx)

add_executable(test-g2packet tests/test_g2packet.cpp)
target_link_libraries(test-g2packet PRIVATE shareaza-engine)
add_test(NAME g2packet COMMAND test-g2packet)

add_executable(test-settings tests/test_settings.cpp)
target_link_libraries(test-settings PRIVATE shareaza-engine)
add_test(NAME settings COMMAND test-settings)

add_executable(test-com tests/test_com.cpp)
target_link_libraries(test-com PRIVATE shareaza-engine)
add_test(NAME com COMMAND test-com)

add_executable(test-strings tests/test_strings.cpp)
target_link_libraries(test-strings PRIVATE shareaza-engine)
add_test(NAME strings COMMAND test-strings)

add_executable(test-sessions tests/test_sessions.cpp)
target_link_libraries(test-sessions PRIVATE shareaza-engine)
target_include_directories(test-sessions PRIVATE engine)
add_test(NAME sessions COMMAND test-sessions)
set_tests_properties(sessions PROPERTIES ENVIRONMENT "SHAREAZA_DATA_DIR=${SHAREAZA_SRC}")

add_executable(test-resources tests/test_resources.cpp)
target_link_libraries(test-resources PRIVATE shareaza-engine)
target_compile_definitions(test-resources PRIVATE SHAREAZA_SRC="${SHAREAZA_SRC}")
add_dependencies(test-resources shareaza-data)
add_test(NAME resources COMMAND test-resources)
set_tests_properties(resources PROPERTIES ENVIRONMENT "SHAREAZA_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}")

# TlsTest, the TLS suite Windows runs against Schannel, against the OpenSSL
# port: CTlsClient and TlsVerify alone, without the engine. ctest runs the
# offline tests; tools/tls-local-test.sh runs the ones against local servers.
add_executable(tls-test ${SHAREAZA_SRC}/TlsTest/TlsTest.cpp ${SHAREAZA_SRC}/TlsTest/TlsTestMain.cpp
	${SHAREAZA_SRC}/shareaza/TlsVerify.cpp engine/TlsLinux.cpp)
target_include_directories(tls-test PRIVATE ${SHAREAZA_SRC}/shareaza)
target_link_libraries(tls-test PRIVATE shareaza-compat OpenSSL::SSL OpenSSL::Crypto)
add_test(NAME tls COMMAND tls-test --offline)

add_executable(test-tls tests/test_tls.cpp ${SHAREAZA_SRC}/shareaza/TlsVerify.cpp engine/TlsLinux.cpp)
target_include_directories(test-tls PRIVATE ${SHAREAZA_SRC}/shareaza)
target_link_libraries(test-tls PRIVATE shareaza-compat OpenSSL::SSL OpenSSL::Crypto)
add_test(NAME tls-verify COMMAND test-tls)

add_executable(test-hashlib tests/test_hashlib.cpp)
target_link_libraries(test-hashlib PRIVATE hashlib)
add_test(NAME hashlib COMMAND test-hashlib)

# linux/media alone (image codecs, FFmpeg, libarchive), then the engine over
# it (CImageFile, the library builder's metadata and thumbnails). Audio and
# video samples come from the ffmpeg program; without it those are skipped.
add_executable(test-media tests/test_media.cpp)
target_link_libraries(test-media PRIVATE shareaza-media)
add_test(NAME media COMMAND test-media)

add_executable(test-metadata tests/test_metadata.cpp)
target_link_libraries(test-metadata PRIVATE shareaza-engine)
add_dependencies(test-metadata shareaza-data)
add_test(NAME metadata COMMAND test-metadata)
set_tests_properties(metadata PROPERTIES ENVIRONMENT "SHAREAZA_DATA_DIR=${CMAKE_CURRENT_BINARY_DIR}")
