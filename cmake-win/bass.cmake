# downloads the prebuilt BASS libraries, collects their headers in BASS_INCLUDE_DIR and their x64 dlls in BASS_DLLS
set(BASS_DIR "${CMAKE_BINARY_DIR}/deps/bass")
set(BASS_INCLUDE_DIR "${BASS_DIR}/include")
set(BASS_DLLS "")

# downloads and unpacks the zip of a deps.lock entry to ${BASS_DIR}/<entry>
function(unpack_bass dep)
    string(TOLOWER "${dep}" name)
    cmake_path(GET ${dep}_URL FILENAME filename)
    set(zip "${CMAKE_CURRENT_LIST_DIR}/depcache/${name}/${filename}")
    file(DOWNLOAD "${${dep}_URL}" "${zip}" EXPECTED_HASH SHA256=${${dep}_SHA256})
    file(ARCHIVE_EXTRACT INPUT "${zip}" DESTINATION "${BASS_DIR}/${dep}")
endfunction()

# the header zips also have dlls, which may be older than the ones from the library zips
foreach(_dep BASS BASSFX BASSMIX BASSLOUD BASSASIO BASSWASAPI BASSFLAC)
    unpack_bass(${_dep})
    file(GLOB _dlls "${BASS_DIR}/${_dep}/x64/*.dll")
    list(APPEND BASS_DLLS ${_dlls})
endforeach()

foreach(_dep BASS_HEADER BASSFX BASSMIX BASSLOUD BASSASIO BASSWASAPI_HEADER)
    unpack_bass(${_dep})
    file(GLOB _headers "${BASS_DIR}/${_dep}/*.h" "${BASS_DIR}/${_dep}/c/*.h")
    file(COPY ${_headers} DESTINATION "${BASS_INCLUDE_DIR}")
endforeach()
