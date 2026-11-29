# This file is part of the LibreStudio project.
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at http://mozilla.org/MPL/2.0/.

# Vendoring drivers for md4c and md4c-html, invoked by librestudio_pkgconfig()
# (cmake/LibreStudioTarballs.cmake, called from sc/sw's own CMakeLists.txt)
# only when the respective system package is not found. md4c and md4c-html
# are resolved by two INDEPENDENT calls (md4c and md4c-html are resolved
# separately -- a deliberate, small behavior change from the pre-refactor
# "no system md4c-html -> vendor BOTH" coupling, since they are genuinely
# independent system packages), both pointing at this same driver file.
#
# One shared tarball (librestudio_fetch_tarball() is idempotent via its own
# stamp file, so calling it twice -- once per driver, in whichever order
# librestudio_vendor_md4c()/librestudio_vendor_md4c_html() happen to run --
# just returns the already-unpacked md4c_SOURCE_DIR the second time).
function(librestudio_vendor_md4c)
    message(STATUS "md4c: no system package found -- building md4c 0.5.3 from source")

    # This port's own pin, first taken from download.lst's MD4C_TARBALL/
    # MD4C_SHA256SUM and cross-checked against the real downloaded file's own
    # sha256sum.  It no longer matches download.lst, which upstream has since
    # moved to md4c-0.6.0.tar.gz (689334c8b979 "md4c: upgrade to 0.6.0");
    # bumping it here is a separate decision from getting this build to link,
    # so the pin -- and this sentence -- stay where they are until it is made.
    librestudio_fetch_tarball(md4c md4c-release-0.5.3.tar.gz
        353c346f376b87c954a13f3415ede2d51264cc61dc5abcd38ff1d2aa0d059b9e)

    # The version this driver really builds, exported for
    # cmake/LibreStudioConfigHeaders.cmake to write into config_md4c.h.  The
    # pair cannot be copied from configure.ac's MD4C_MAJOR/MD4C_MINOR default
    # of 0/6, which is not a constant but the version of configure.ac's own
    # bundled tarball (0.6.0 since the same upstream bump); this port vendors
    # 0.5.3, so the number travels with the pin above instead of being
    # repeated somewhere else.  sw/source/filter/md/mdcallbcks.cxx picks
    # md4c's callback-API shape from it, so a wrong pair compiles the 0.6
    # signatures against 0.5 headers.
    set(LIBRESTUDIO_MD4C_VENDOR_VERSION "0.5.3" CACHE INTERNAL "" FORCE)

    # StaticLibrary_md4c.mk's own source list, transcribed verbatim
    # (re-verified against the real 0.5.3 tarball: all 3 files exist, 0
    # missing). No patches (UnpackedTarball_md4c.mk names none).
    add_library(md4c STATIC
        "${md4c_SOURCE_DIR}/src/entity.c"
        "${md4c_SOURCE_DIR}/src/md4c.c")
    target_include_directories(md4c PUBLIC "${md4c_SOURCE_DIR}/src")
    target_compile_options(md4c PRIVATE -w)

    librestudio_vendor_set_target(MD4C md4c)
endfunction()

function(librestudio_vendor_md4c_html)
    message(STATUS "md4c-html: no system package found -- building md4c-html 0.5.3 from source")

    # md4c-html.c is a separate translation unit on top of md4c's own AST
    # (#include "md4c.h", calls md_parse()) -- resolved lazily here (system
    # or vendored, whichever md4c itself needs independently) rather than
    # assumed vendored, since md4c and md4c-html are now independently
    # resolved system-or-vendor decisions.
    librestudio_pkgconfig(
        MODULES md4c
        TARGET_VAR _md4c_html_md4c_target)

    librestudio_fetch_tarball(md4c md4c-release-0.5.3.tar.gz
        353c346f376b87c954a13f3415ede2d51264cc61dc5abcd38ff1d2aa0d059b9e)

    add_library(md4c_html STATIC "${md4c_SOURCE_DIR}/src/md4c-html.c")
    target_include_directories(md4c_html PUBLIC "${md4c_SOURCE_DIR}/src")
    target_compile_options(md4c_html PRIVATE -w)
    target_link_libraries(md4c_html PUBLIC ${_md4c_html_md4c_target})

    librestudio_vendor_set_target(MD4C_HTML md4c_html)
endfunction()
