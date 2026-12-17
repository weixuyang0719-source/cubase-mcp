# Only a successful build of all three workers can issue a new manifest.
foreach(tool PatchDesk Wire NexusGraph)
    file(SHA256 "${HOST_DIR}/${tool}.exe" ${tool}_hash)
endforeach()
file(COPY_FILE "${SDK}/LICENSE.txt" "${HOST_DIR}/VST3-SDK-LICENSE.txt" ONLY_IF_DIFFERENT)
file(WRITE "${HOST_DIR}/host.json.tmp"
    "{\n  \"schema\": 1,\n  \"sha256\": {\n"
    "    \"PatchDesk.exe\": \"${PatchDesk_hash}\",\n"
    "    \"Wire.exe\": \"${Wire_hash}\",\n"
    "    \"NexusGraph.exe\": \"${NexusGraph_hash}\"\n  }\n}\n")
file(RENAME "${HOST_DIR}/host.json.tmp" "${HOST_DIR}/host.json")
message(STATUS "Local synth host manifest: ${HOST_DIR}/host.json")
