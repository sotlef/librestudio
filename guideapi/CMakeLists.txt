# This file is part of the LibreStudio project.
#
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at http://mozilla.org/MPL/2.0/.

# guideapi -- the UNO API of "Guide" (com.sun.star.guide.*): structured
# project/topic/content model, storage formats, export and import services,
# templates and plugins. Original LibreStudio API, built like codeapi.

librestudio_uno_api_rdb(guideapi
    IDL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT   "${CMAKE_BINARY_DIR}/UnoApiTarget/guideapi.rdb"
    DEP_RDBS "${udkapi_RDB}" "${offapi_RDB}")

librestudio_uno_api_headers(guideapi_normal
    RDB         "${guideapi_RDB}"
    OUTPUT_DIR  "${CMAKE_BINARY_DIR}/UnoApiHeadersTarget/guideapi/normal"
    VARIANT     normal
    EXTRA_RDBS  "${udkapi_RDB}" "${offapi_RDB}")

install(FILES "${guideapi_RDB}" DESTINATION program/types)
