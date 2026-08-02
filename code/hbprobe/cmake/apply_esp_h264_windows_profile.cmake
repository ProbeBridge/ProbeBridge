set(_hbprobe_root "${CMAKE_CURRENT_LIST_DIR}/..")
set(_hbprobe_h264_nal
    "${_hbprobe_root}/managed_components/espressif__esp_h264/hw/src/h264_nal.c")
set(_hbprobe_h264_profile_patch
    "${_hbprobe_root}/patches/esp_h264_windows_profile.patch")

if(NOT EXISTS "${_hbprobe_h264_nal}")
    message(FATAL_ERROR
        "esp_h264 managed component is missing; resolve IDF dependencies first")
endif()

execute_process(
    COMMAND git rev-parse --show-toplevel
    WORKING_DIRECTORY "${_hbprobe_root}"
    RESULT_VARIABLE _hbprobe_h264_git_root_result
    OUTPUT_VARIABLE _hbprobe_h264_git_root
    ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(_hbprobe_h264_git_root_result EQUAL 0)
    file(RELATIVE_PATH _hbprobe_h264_git_prefix
         "${_hbprobe_h264_git_root}" "${_hbprobe_root}")
    file(TO_CMAKE_PATH "${_hbprobe_h264_git_prefix}"
         _hbprobe_h264_git_prefix)
    set(_hbprobe_h264_apply_working_directory
        "${_hbprobe_h264_git_root}")
    if(NOT _hbprobe_h264_git_prefix STREQUAL "" AND
       NOT _hbprobe_h264_git_prefix STREQUAL ".")
        set(_hbprobe_h264_apply_directory_arg
            "--directory=${_hbprobe_h264_git_prefix}")
    endif()
else()
    set(_hbprobe_h264_apply_working_directory "${_hbprobe_root}")
endif()

file(READ "${_hbprobe_h264_nal}" _hbprobe_h264_nal_contents)
string(FIND "${_hbprobe_h264_nal_contents}"
       "HBPROBE_WINDOWS_H264_PROFILE_4240"
       _hbprobe_h264_profile_marker)
if(_hbprobe_h264_profile_marker EQUAL -1)
    execute_process(
        COMMAND git -c core.autocrlf=false apply --recount
                --whitespace=nowarn ${_hbprobe_h264_apply_directory_arg}
                "${_hbprobe_h264_profile_patch}"
        WORKING_DIRECTORY "${_hbprobe_h264_apply_working_directory}"
        RESULT_VARIABLE _hbprobe_h264_profile_patch_result
        OUTPUT_VARIABLE _hbprobe_h264_profile_patch_stdout
        ERROR_VARIABLE _hbprobe_h264_profile_patch_stderr
    )
    if(NOT _hbprobe_h264_profile_patch_result EQUAL 0)
        message(FATAL_ERROR
            "Failed to apply esp_h264 Windows profile patch:\n"
            "${_hbprobe_h264_profile_patch_stdout}"
            "${_hbprobe_h264_profile_patch_stderr}")
    endif()

    file(READ "${_hbprobe_h264_nal}" _hbprobe_h264_nal_contents)
    string(FIND "${_hbprobe_h264_nal_contents}"
           "HBPROBE_WINDOWS_H264_PROFILE_4240"
           _hbprobe_h264_profile_marker)
    if(_hbprobe_h264_profile_marker EQUAL -1)
        message(FATAL_ERROR
            "esp_h264 profile patch command succeeded but its marker is missing")
    endif()
    message(STATUS "Applied HBProbe esp_h264 Windows profile patch")
endif()

unset(_hbprobe_root)
unset(_hbprobe_h264_nal)
unset(_hbprobe_h264_profile_patch)
unset(_hbprobe_h264_git_root_result)
unset(_hbprobe_h264_git_root)
unset(_hbprobe_h264_git_prefix)
unset(_hbprobe_h264_apply_working_directory)
unset(_hbprobe_h264_apply_directory_arg)
unset(_hbprobe_h264_nal_contents)
unset(_hbprobe_h264_profile_marker)
unset(_hbprobe_h264_profile_patch_result)
unset(_hbprobe_h264_profile_patch_stdout)
unset(_hbprobe_h264_profile_patch_stderr)
