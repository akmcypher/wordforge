# Writes an SPDX 2.3 software bill of materials for this build to
# ${CMAKE_BINARY_DIR}/wordforge.spdx.json: Wordforge and the libraries it links directly,
# with the versions found at configure time. Transitive system libraries (zlib, libpng,
# expat and so on) belong to the platform packages and are not listed.
string(TIMESTAMP wordforge_sbom_created "%Y-%m-%dT%H:%M:%SZ" UTC)
string(SHA1 wordforge_sbom_id "${PROJECT_VERSION}-${WORDFORGE_BUILD_ID}-${wordforge_sbom_created}-${CMAKE_SYSTEM_NAME}")
set(wordforge_sbom_packages "")
set(wordforge_sbom_relations "")
# name, version, SPDX license expression, download location
function(wordforge_sbom_package name version license location)
  if(NOT version)
    set(version "NOASSERTION")
  endif()
  string(MAKE_C_IDENTIFIER "${name}" id)
  string(REPLACE "_" "-" id "${id}")
  string(APPEND wordforge_sbom_packages ",
    {\"name\": \"${name}\", \"SPDXID\": \"SPDXRef-${id}\", \"versionInfo\": \"${version}\",
     \"downloadLocation\": \"${location}\", \"filesAnalyzed\": false,
     \"licenseConcluded\": \"NOASSERTION\", \"licenseDeclared\": \"${license}\",
     \"copyrightText\": \"NOASSERTION\"}")
  string(APPEND wordforge_sbom_relations ",
    {\"spdxElementId\": \"SPDXRef-Wordforge\", \"relationshipType\": \"DEPENDS_ON\",
     \"relatedSpdxElement\": \"SPDXRef-${id}\"}")
  set(wordforge_sbom_packages "${wordforge_sbom_packages}" PARENT_SCOPE)
  set(wordforge_sbom_relations "${wordforge_sbom_relations}" PARENT_SCOPE)
endfunction()
wordforge_sbom_package("Qt" "${Qt6_VERSION}" "LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only"
                       "https://download.qt.io/")
wordforge_sbom_package("ICU" "${ICU_icu-uc_VERSION}" "Unicode-3.0" "https://github.com/unicode-org/icu")
wordforge_sbom_package("pugixml" "${XML_VERSION}" "MIT" "https://github.com/zeux/pugixml")
wordforge_sbom_package("libzip" "${ZIP_VERSION}" "BSD-3-Clause" "https://libzip.org/")
if(NOT WORDFORGE_FORMATS_ONLY)
  wordforge_sbom_package("HarfBuzz" "${TYPOGRAPHY_harfbuzz_VERSION}" "MIT-Modern-Variant"
                         "https://github.com/harfbuzz/harfbuzz")
  # pkg-config reports FreeType's libtool version; the release is in freetype.h.
  set(wordforge_freetype_version "")
  find_file(wordforge_freetype_header freetype/freetype.h PATHS ${TYPOGRAPHY_INCLUDE_DIRS} NO_DEFAULT_PATH)
  if(wordforge_freetype_header)
    file(STRINGS "${wordforge_freetype_header}" wordforge_freetype_lines
         REGEX "^#define FREETYPE_(MAJOR|MINOR|PATCH) +[0-9]+")
    foreach(part MAJOR MINOR PATCH)
      string(REGEX MATCH "FREETYPE_${part} +([0-9]+)" _ "${wordforge_freetype_lines}")
      list(APPEND wordforge_freetype_version "${CMAKE_MATCH_1}")
    endforeach()
    list(JOIN wordforge_freetype_version "." wordforge_freetype_version)
  endif()
  wordforge_sbom_package("FreeType" "${wordforge_freetype_version}" "FTL OR GPL-2.0-or-later"
                         "https://freetype.org/")
  wordforge_sbom_package("Skia" "${SKIA_VERSION}" "BSD-3-Clause" "https://skia.googlesource.com/skia")
  wordforge_sbom_package("Hunspell" "${HUNSPELL_VERSION}"
                         "MPL-1.1 OR GPL-2.0-or-later OR LGPL-2.1-or-later"
                         "https://github.com/hunspell/hunspell")
endif()
if(BUILD_TESTING)
  wordforge_sbom_package("GoogleTest" "${GTest_VERSION}" "BSD-3-Clause"
                         "https://github.com/google/googletest")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/wordforge.spdx.json" "{
  \"spdxVersion\": \"SPDX-2.3\",
  \"dataLicense\": \"CC0-1.0\",
  \"SPDXID\": \"SPDXRef-DOCUMENT\",
  \"name\": \"Wordforge ${PROJECT_VERSION} (${WORDFORGE_BUILD_ID}, ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR})\",
  \"documentNamespace\": \"https://github.com/akmcypher/wordforge/spdx/${wordforge_sbom_id}\",
  \"creationInfo\": {\"created\": \"${wordforge_sbom_created}\",
                   \"creators\": [\"Tool: CMake ${CMAKE_VERSION}\", \"Tool: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}\"]},
  \"packages\": [
    {\"name\": \"Wordforge\", \"SPDXID\": \"SPDXRef-Wordforge\", \"versionInfo\": \"${PROJECT_VERSION}\",
     \"downloadLocation\": \"git+https://github.com/akmcypher/wordforge@${WORDFORGE_BUILD_ID}\",
     \"filesAnalyzed\": false, \"licenseConcluded\": \"Apache-2.0\", \"licenseDeclared\": \"Apache-2.0\",
     \"copyrightText\": \"NOASSERTION\"}${wordforge_sbom_packages}
  ],
  \"relationships\": [
    {\"spdxElementId\": \"SPDXRef-DOCUMENT\", \"relationshipType\": \"DESCRIBES\",
     \"relatedSpdxElement\": \"SPDXRef-Wordforge\"}${wordforge_sbom_relations}
  ]
}
")
