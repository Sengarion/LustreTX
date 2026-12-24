# The upstream wrapper always reports success after the void JUCE callback.
# Adapt only this call in the build directory. Leave the fetched sources and
# upstream stream handling, lock and successful host rescan intact.
function(lustre_clap_state_adapter)
    get_target_property(root clap_juce_sources CLAP_JUCE_SOURCE_DIR)
    set(wrapper "${root}/src/wrapper/clap-juce-wrapper.cpp")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${wrapper}")
    file(READ "${wrapper}" source)
    set(call "processor->setStateInformation(chunkMemory.getData(), (int)chunkMemory.getSize());")
    set(replacement [=[
        auto* lustre = dynamic_cast<LustreAudioProcessor*>(processor.get());
        if (lustre == nullptr || chunkMemory.getSize() > (size_t) (std::numeric_limits<int>::max)()
            || !lustre->restoreState(chunkMemory.getData(), (int)chunkMemory.getSize()))
        {
            chunkMemory.reset();
            return false;
        }]=])
    string(REPLACE "${call}" "${replacement}" adapted "${source}")
    if(adapted STREQUAL source)
        message(FATAL_ERROR "CLAP state loader changed. Review cmake/LustreClapState.cmake before updating the wrapper.")
    endif()
    string(REPLACE "// So we just have to assume it works." "// Use the Lustre processor's checked restore." adapted "${adapted}")
    # Linux: after the wrapper's own JUCE headers, which must be the first to ask JUCE for the X11 ones.
    # Elsewhere: first, because the wrapper brings in the Windows headers, whose macros break juce_dsp.
    set(first_clap "#include <clap/helpers/checking-level.hh>")
    string(FIND "${adapted}" "${first_clap}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "CLAP wrapper includes changed. Review cmake/LustreClapState.cmake before updating the wrapper.")
    endif()
    string(REPLACE "${first_clap}" "#include <limits>\n#include \"PluginProcessor.h\"\n${first_clap}" adapted "${adapted}")
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/LustreClap")
    file(GENERATE OUTPUT "${dir}/clap-juce-wrapper.cpp"
         CONTENT "#include <limits>\n#ifndef __linux__\n #include \"PluginProcessor.h\"\n#endif\n${adapted}")
    set(unit "clap-juce-wrapper.cpp")
    if(APPLE)
        # The Objective-C++ shim includes the adjacent wrapper by filename.
        set(unit "clap-juce-mac.mm")
        configure_file("${root}/src/wrapper/${unit}" "${dir}/${unit}" COPYONLY)
    endif()
    get_target_property(units clap_juce_sources INTERFACE_SOURCES)
    list(TRANSFORM units REPLACE "^.*/${unit}$" "${dir}/${unit}")
    if(NOT "${dir}/${unit}" IN_LIST units)
        message(FATAL_ERROR "CLAP wrapper translation unit missing")
    endif()
    set_property(TARGET clap_juce_sources PROPERTY INTERFACE_SOURCES "${units}")
endfunction()
lustre_clap_state_adapter()
