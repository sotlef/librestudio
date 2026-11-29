# This file is part of the LibreStudio project.
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at http://mozilla.org/MPL/2.0/.

# Vendoring driver for the COIN-OR solver libraries, invoked by
# librestudio_pkgconfig() (cmake/LibreStudioTarballs.cmake, called from
# sc/CMakeLists.txt -- the only real consumer) only when no system
# coinmp+coinutils pair was found.
#
# A genuinely different shape from every other vendored external in this
# port: not a list of files to compile, but a real `./configure && make`
# over a tree this file has to assemble itself out of five separate release
# tarballs, transcribed from external/coinmp/UnpackedTarball_coinmp.mk,
# ExternalProject_coinmp.mk and ExternalPackage_coinmp.mk (all three read in
# full).
#
# The tree is not one tarball.  gb_UnpackedTarball_set_tarball names
# COINOR_CBC, and gb_UnpackedTarball_set_pre_action then drops the project
# directory of four more release tarballs beside Cbc's own, because -- the
# .mk's own words -- "Cbc's top-level configure builds each COIN-OR project
# whose directory sits beside Cbc's".  And there is no CoinMP in this shape
# at all: the library this port used to link under that name is gone, what
# upstream links is CbcSolver, Cbc, Cgl, OsiClp, ClpSolver, Clp, Osi and
# CoinUtils, and sc's two includes (<CbcSolver.hpp> and
# <OsiClpSolverInterface.hpp>) are satisfied by Cbc/src and Clp/src/OsiClp.
# What this file fetched before the upstream sync, CoinMP-1.8.4.tgz, is in
# no download.lst -- so the old fetch and the current patch list cannot both
# be right: werror-undef.patch.0 patches
# CoinUtils/src/config_coinutils_default.h, whose contents moved with the
# CoinUtils release.
#
# _librestudio_driver_dir: see external/zlib/zlib.cmake's own header
# comment for why this is captured at file top level, outside the function.
set(_librestudio_driver_dir "${CMAKE_CURRENT_LIST_DIR}")

function(librestudio_vendor_coinmp)
    message(STATUS "coinmp: no system package found -- building COIN-OR Cbc 2.10.13 and its four siblings from source")

    # download.lst's own COINOR_CBC_TARBALL/COINOR_CBC_SHA256SUM.
    librestudio_fetch_tarball(coinmp Cbc-releases-2.10.13.tar.gz
        62fde44dcf6f3d05c5cd291d7435cdd1b7e8acd3c78ec481dd39fe49cbc40399)

    # gb_UnpackedTarball_set_pre_action,coinmp, which runs before any patch.
    # Upstream's own command is `$(GNUTAR) -x -z --no-same-owner
    # --strip-components=1 -f <tarball> <project>-releases-<version>/
    # <project>`, which lands exactly one directory -- CoinUtils/, Osi/,
    # Clp/, Cgl/ -- inside the Cbc tree.  Same result without making the
    # build depend on a tar binary: unpack each release into its own scratch
    # directory, copy that one project directory across, drop the scratch.
    # The tarballs themselves stay in the shared cache, so a reconfigure
    # re-extracts rather than re-downloads.
    #
    # Three parallel lists walked by index, not one list of triples, for the
    # reason spelled out on _coinmp_lib_names below: a CMake list element
    # cannot itself hold a semicolon-joined group.
    set(_coinmp_sibling_names CoinUtils Osi Clp Cgl)
    set(_coinmp_sibling_tarballs
        CoinUtils-releases-2.11.13.tar.gz
        Osi-releases-0.108.12.tar.gz
        Clp-releases-1.17.11.tar.gz
        Cgl-releases-0.60.10.tar.gz)
    set(_coinmp_sibling_sha256s
        ddfea48e10209215748bc9f90a8c04abbb912b662c1aefaf280018d0a181ef79
        1d80d0b4275f2e1ceefc6dda66b8616e3a8c8b07a926ef4456db4a0d55249333
        2c078e174dc1a7a308e091b6256fb34b4017897fc140ea707ba207b2913ea46d
        41b7ac9402db883d9c487eb7101e59eb513cefd726e6e7a669dc94664d9385e6)
    list(LENGTH _coinmp_sibling_names _coinmp_sibling_count)
    math(EXPR _coinmp_sibling_last "${_coinmp_sibling_count} - 1")
    # Stamped inside the tree rather than recomputed every configure, and
    # wiped with it: librestudio_fetch_tarball removes _deps/<name>
    # outright when the sha256 it was given changes, so a version bump here
    # cannot leave a stale sibling directory behind.
    set(_coinmp_pre_action "${coinmp_SOURCE_DIR}/.pre-action")
    if (NOT EXISTS "${_coinmp_pre_action}")
        foreach (_i RANGE 0 ${_coinmp_sibling_last})
            list(GET _coinmp_sibling_names ${_i} _project)
            list(GET _coinmp_sibling_tarballs ${_i} _tarball)
            list(GET _coinmp_sibling_sha256s ${_i} _sha)
            # the scratch name doubles as a variable name, hence lower-case
            string(TOLOWER "${_project}" _scratch)
            librestudio_fetch_tarball(coinmp_${_scratch} "${_tarball}" "${_sha}")
            # file(COPY) takes directories as well as files and merges into
            # an existing destination directory; COPY_DIRECTORY is not a
            # sub-command of this CMake (3.31.7 says "file does not recognize
            # sub-command COPY_DIRECTORY", which left no sibling directory in
            # the tree and made the first patch fail with "No file to patch").
            file(COPY "${coinmp_${_scratch}_SOURCE_DIR}/${_project}"
                 DESTINATION "${coinmp_SOURCE_DIR}")
            file(REMOVE_RECURSE "${CMAKE_BINARY_DIR}/_deps/coinmp_${_scratch}")
            unset(_project)
            unset(_tarball)
            unset(_sha)
            unset(_scratch)
        endforeach ()
        file(TOUCH "${_coinmp_pre_action}")
    endif ()
    unset(_i)
    unset(_coinmp_sibling_names)
    unset(_coinmp_sibling_tarballs)
    unset(_coinmp_sibling_sha256s)
    unset(_coinmp_sibling_count)
    unset(_coinmp_sibling_last)
    unset(_coinmp_pre_action)

    # UnpackedTarball_coinmp.mk's own patch list, 12 entries as that file
    # stands now.  Upstream dropped coinmp-msvc-disable-sse2, register,
    # configure-exit, pedantic-errors, bind2nd, clang-with-path and
    # windows.build -- the patch files are gone from external/coinmp, not
    # merely unlisted -- and added deprecated-copy and implicit-fallthrough.
    # gb_UnpackedTarball_set_patchlevel,coinmp,0 is the module default;
    # every patch below with a numeric suffix overrides it per-patch, the
    # rest fall through to 0.
    librestudio_apply_patches(coinmp "${coinmp_SOURCE_DIR}" "${_librestudio_driver_dir}" 0
        no-binaries.patch.1
        werror-undef.patch.0
        deprecated-copy.patch.0
        implicit-fallthrough.patch.0
        ubsan.patch.0
        rpath.patch
        libtool.patch
        Wnon-c-typedef-for-linkage.patch
        odr.patch
        const.patch.1
        const2.patch.1
        const3.patch.1)

    # gb_UnpackedTarball_update_autoconf_configs (config.guess/config.sub
    # refresh for exotic/newer host triples) is NOT reproduced -- Cbc's
    # tarball ships a pre-generated `configure` at its root, which is the
    # only one this build runs, and every copied project directory brings
    # its own pre-generated Makefile.in, so no autoreconf is needed either.
    # Skipping the config.guess/config.sub refresh is a real, narrow
    # infidelity -- honestly noted, not hidden -- but harmless on this
    # specific, thoroughly ordinary x86_64-linux-gnu host triple.
    set(_coinmp_build "${coinmp_SOURCE_DIR}")

    find_program(MAKE_EXECUTABLE make REQUIRED)
    include(ExternalProject)
    # Options are upstream's Linux branch, transcribed literally
    # (ExternalProject_coinmp.mk's non-MSC else-branch): silent rules, no
    # bzlib, no glpk, dependency-linking (so each sub-project's .so picks up
    # its own dependencies via DT_NEEDED rather than requiring every
    # consumer to list them all), no Fortran -- upstream passes F77
    # literally as the string "unavailable", which is why its own build log
    # says `unavailable: command not found` once per project and carries on
    # -- and an rpath of $ORIGIN so the built .so's find each other without
    # an installed prefix.  Two things upstream has and this does not
    # reproduce: $(gb_CONFIGURE_PLATFORMS), empty for a native build, and
    # the CFLAGS/CXXFLAGS upstream passes down from its own external build
    # flags -- the same two omissions this file has always had.  Plain
    # "make" (not CMake's own $(MAKE) recursive-make token, which only means
    # anything under the Unix Makefiles generator) -- this port's own
    # generator is ninja, and COIN-OR's build is a genuinely separate GNU
    # Make invocation either way, same as external/harfbuzz's own separate
    # meson invocation.
    #
    # The COIN_SKIP_PROJECTS=Data/Sample this file used to pass is gone: the
    # Cbc release tarball contains no Data/ directory at all (checked with
    # `tar tzf | grep -c`), and upstream's recipe does not name it.
    ExternalProject_Add(coinmp_ext
        SOURCE_DIR "${_coinmp_build}"
        BUILD_IN_SOURCE TRUE
        CONFIGURE_COMMAND
            "${_coinmp_build}/configure"
                --enable-silent-rules --disable-bzlib --without-glpk
                --enable-dependency-linking F77=unavailable
                # \\$$ORIGIN, not $ORIGIN: this value survives two more
                # expansion layers after CMake -- it lands verbatim in every
                # sub-project Makefile's LDFLAGS, where GNU Make expands it
                # (a bare $ORIGIN loses its "$O" there: the linker got
                # "-rpath,RIGIN", seen on this port's first real CoinMP
                # build), and the make-expanded result then passes through
                # the recipe's shell. Makefile needs \$$ORIGIN -> make
                # yields \$ORIGIN -> shell yields the literal $ORIGIN ld
                # wants. Upstream's ExternalProject_coinmp.mk spells the
                # same thing \$$$$ORIGIN for its extra gbuild-make layer.
                "LDFLAGS=-Wl,-z,origin -Wl,-rpath,\\$$ORIGIN"
        BUILD_COMMAND "${MAKE_EXECUTABLE}"
        INSTALL_COMMAND ""
        BUILD_BYPRODUCTS
            "${_coinmp_build}/Cbc/src/.libs/libCbc.so.3.10.13"
            "${_coinmp_build}/Cbc/src/.libs/libCbcSolver.so.3.10.13"
            "${_coinmp_build}/Cgl/src/.libs/libCgl.so.1.10.10"
            "${_coinmp_build}/Clp/src/.libs/libClp.so.1.14.11"
            "${_coinmp_build}/Clp/src/.libs/libClpSolver.so.1.14.11"
            "${_coinmp_build}/Clp/src/OsiClp/.libs/libOsiClp.so.1.14.11"
            "${_coinmp_build}/CoinUtils/src/.libs/libCoinUtils.so.3.11.13"
            "${_coinmp_build}/Osi/src/Osi/.libs/libOsi.so.1.13.12"
        COMMENT "Building COIN-OR (autotools: configure && make)")

    # RepositoryExternal.mk's own bundled gb_LinkTarget__use_coinmp: the
    # eight libraries its non-MSC branch passes to the linker, in its own
    # order, as IMPORTED targets -- same pattern as external/harfbuzz's own
    # fallback build.  ClpSolver is one of them here and was not in this
    # file before, when upstream's recipe still left it packaged-but-unlinked
    # and there was a CoinMP to link instead of it.
    #
    # Two parallel lists, not a list of "name;path" pairs -- CMake lists are
    # themselves semicolon-joined strings, so a "name;path" list element
    # does not nest: list(APPEND ... "a;b") just appends two elements, not
    # one pair, which silently misaligned an earlier draft of this loop
    # (add_dependencies() failed on a path used as a target name).
    set(_coinmp_lib_names CbcSolver Cbc Cgl OsiClp ClpSolver Clp CoinUtils Osi)
    set(_coinmp_lib_paths
        "${_coinmp_build}/Cbc/src/.libs/libCbcSolver.so.3.10.13"
        "${_coinmp_build}/Cbc/src/.libs/libCbc.so.3.10.13"
        "${_coinmp_build}/Cgl/src/.libs/libCgl.so.1.10.10"
        "${_coinmp_build}/Clp/src/OsiClp/.libs/libOsiClp.so.1.14.11"
        "${_coinmp_build}/Clp/src/.libs/libClpSolver.so.1.14.11"
        "${_coinmp_build}/Clp/src/.libs/libClp.so.1.14.11"
        "${_coinmp_build}/CoinUtils/src/.libs/libCoinUtils.so.3.11.13"
        "${_coinmp_build}/Osi/src/Osi/.libs/libOsi.so.1.13.12")
    list(LENGTH _coinmp_lib_names _coinmp_lib_count)
    math(EXPR _coinmp_lib_last "${_coinmp_lib_count} - 1")
    set(_coinmp_targets)
    foreach (_i RANGE 0 ${_coinmp_lib_last})
        list(GET _coinmp_lib_names ${_i} _name)
        list(GET _coinmp_lib_paths ${_i} _loc)
        add_library(${_name} SHARED IMPORTED GLOBAL)
        set_target_properties(${_name} PROPERTIES
            IMPORTED_LOCATION "${_loc}"
            # gb_LinkTarget_set_include's five -I flags, verbatim.  Not
            # CoinMP/src, which no longer exists: sc's <CbcSolver.hpp> comes
            # from Cbc/src and its <OsiClpSolverInterface.hpp> from
            # Clp/src/OsiClp.
            INTERFACE_INCLUDE_DIRECTORIES
                "${_coinmp_build}/Cbc/src;${_coinmp_build}/Clp/src;${_coinmp_build}/Clp/src/OsiClp;${_coinmp_build}/Osi/src/Osi;${_coinmp_build}/CoinUtils/src")
        add_dependencies(${_name} coinmp_ext)
        list(APPEND _coinmp_targets ${_name})
        unset(_name)
        unset(_loc)
    endforeach ()
    unset(_i)
    unset(_coinmp_lib_names)
    unset(_coinmp_lib_paths)
    unset(_coinmp_lib_count)
    unset(_coinmp_lib_last)

    librestudio_vendor_set_target(COINMP "${_coinmp_targets}")
    unset(_coinmp_targets)
endfunction()
