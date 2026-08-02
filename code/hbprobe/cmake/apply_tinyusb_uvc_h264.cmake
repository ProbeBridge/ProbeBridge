set(_hbprobe_root "${CMAKE_CURRENT_LIST_DIR}/..")
set(_hbprobe_video_h "${_hbprobe_root}/managed_components/espressif__tinyusb/src/class/video/video.h")
set(_hbprobe_video_device_h "${_hbprobe_root}/managed_components/espressif__tinyusb/src/class/video/video_device.h")
set(_hbprobe_video_device_c "${_hbprobe_root}/managed_components/espressif__tinyusb/src/class/video/video_device.c")
set(_hbprobe_patch "${_hbprobe_root}/patches/tinyusb_uvc_h264.patch")
set(_hbprobe_bulk_patch "${_hbprobe_root}/patches/tinyusb_uvc_bulk_payload.patch")
set(_hbprobe_still_patch "${_hbprobe_root}/patches/tinyusb_uvc_still.patch")
set(_hbprobe_probe_ranges_patch "${_hbprobe_root}/patches/tinyusb_uvc_probe_ranges.patch")

if(NOT EXISTS "${_hbprobe_video_h}")
    message(FATAL_ERROR "TinyUSB managed component is missing; resolve IDF dependencies first")
endif()

# The HBProbe project may itself be a subdirectory of a larger Git worktree.
# In that case `git apply` run from _hbprobe_root silently skips paths that do
# not start with the enclosing worktree prefix and still exits successfully.
# Apply from the actual Git top-level with --directory=<project-relative-path>
# so every patch is anchored to this project.  Outside a Git worktree, git
# apply behaves as a standalone patch utility and _hbprobe_root is correct.
execute_process(
    COMMAND git rev-parse --show-toplevel
    WORKING_DIRECTORY "${_hbprobe_root}"
    RESULT_VARIABLE _hbprobe_git_root_result
    OUTPUT_VARIABLE _hbprobe_git_root
    ERROR_QUIET
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(_hbprobe_git_root_result EQUAL 0)
    file(RELATIVE_PATH _hbprobe_git_prefix "${_hbprobe_git_root}" "${_hbprobe_root}")
    file(TO_CMAKE_PATH "${_hbprobe_git_prefix}" _hbprobe_git_prefix)
    set(_hbprobe_apply_working_directory "${_hbprobe_git_root}")
    if(NOT _hbprobe_git_prefix STREQUAL "" AND
       NOT _hbprobe_git_prefix STREQUAL ".")
        set(_hbprobe_apply_directory_arg "--directory=${_hbprobe_git_prefix}")
    endif()
else()
    set(_hbprobe_apply_working_directory "${_hbprobe_root}")
endif()

file(READ "${_hbprobe_video_h}" _hbprobe_video_h_contents)
file(READ "${_hbprobe_video_device_h}" _hbprobe_video_device_h_contents)
file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
string(FIND "${_hbprobe_video_h_contents}" "TUD_VIDEO_DESC_CS_VS_FMT_H264" _hbprobe_h264_marker)
string(FIND "${_hbprobe_video_device_h_contents}" "tud_video_h264_sof_counter_cb" _hbprobe_h264_header_marker)
string(FIND "${_hbprobe_video_device_contents}" "VIDEO_PAYLOAD_KIND_H264" _hbprobe_h264_device_marker)
if(_hbprobe_h264_marker EQUAL -1 OR
   _hbprobe_h264_header_marker EQUAL -1 OR
   _hbprobe_h264_device_marker EQUAL -1)
    execute_process(
        COMMAND git -c core.autocrlf=false apply --recount --whitespace=nowarn
                ${_hbprobe_apply_directory_arg} "${_hbprobe_patch}"
        WORKING_DIRECTORY "${_hbprobe_apply_working_directory}"
        RESULT_VARIABLE _hbprobe_patch_result
        OUTPUT_VARIABLE _hbprobe_patch_stdout
        ERROR_VARIABLE _hbprobe_patch_stderr
    )
    if(NOT _hbprobe_patch_result EQUAL 0)
        message(FATAL_ERROR
            "Failed to apply TinyUSB UVC H.264 patch:\n${_hbprobe_patch_stdout}${_hbprobe_patch_stderr}")
    endif()
    file(READ "${_hbprobe_video_h}" _hbprobe_video_h_contents)
    file(READ "${_hbprobe_video_device_h}" _hbprobe_video_device_h_contents)
    file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
    string(FIND "${_hbprobe_video_h_contents}" "TUD_VIDEO_DESC_CS_VS_FMT_H264" _hbprobe_h264_marker)
    string(FIND "${_hbprobe_video_device_h_contents}" "tud_video_h264_sof_counter_cb" _hbprobe_h264_header_marker)
    string(FIND "${_hbprobe_video_device_contents}" "VIDEO_PAYLOAD_KIND_H264" _hbprobe_h264_device_marker)
    if(_hbprobe_h264_marker EQUAL -1 OR
       _hbprobe_h264_header_marker EQUAL -1 OR
       _hbprobe_h264_device_marker EQUAL -1)
        message(FATAL_ERROR
            "TinyUSB UVC H.264 patch command succeeded but required markers are missing; patch was skipped or only partially applied")
    endif()
    message(STATUS "Applied HBProbe TinyUSB UVC H.264 support patch")
endif()

file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
string(FIND "${_hbprobe_video_device_contents}" "HBPROBE_VIDEO_BULK_BATCH_PAYLOAD"
       _hbprobe_bulk_payload_marker)
if(_hbprobe_bulk_payload_marker EQUAL -1)
    execute_process(
        COMMAND git -c core.autocrlf=false apply --recount --whitespace=nowarn
                ${_hbprobe_apply_directory_arg} "${_hbprobe_bulk_patch}"
        WORKING_DIRECTORY "${_hbprobe_apply_working_directory}"
        RESULT_VARIABLE _hbprobe_bulk_patch_result
        OUTPUT_VARIABLE _hbprobe_bulk_patch_stdout
        ERROR_VARIABLE _hbprobe_bulk_patch_stderr
    )
    if(NOT _hbprobe_bulk_patch_result EQUAL 0)
        message(FATAL_ERROR
            "Failed to apply TinyUSB UVC Bulk payload patch:\n"
            "${_hbprobe_bulk_patch_stdout}${_hbprobe_bulk_patch_stderr}")
    endif()
    file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
    string(FIND "${_hbprobe_video_device_contents}" "HBPROBE_VIDEO_BULK_BATCH_PAYLOAD"
           _hbprobe_bulk_payload_marker)
    if(_hbprobe_bulk_payload_marker EQUAL -1)
        message(FATAL_ERROR
            "TinyUSB UVC Bulk payload patch command succeeded but its marker is missing; patch was skipped")
    endif()
    message(STATUS "Applied HBProbe TinyUSB UVC Bulk payload patch")
endif()

file(READ "${_hbprobe_video_h}" _hbprobe_video_h_contents)
file(READ "${_hbprobe_video_device_h}" _hbprobe_video_device_h_contents)
file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
string(FIND "${_hbprobe_video_device_contents}" "HBPROBE_UVC_METHOD2_STILL"
       _hbprobe_still_marker)
string(FIND "${_hbprobe_video_h_contents}" "video_still_probe_and_commit_control_t"
       _hbprobe_still_video_marker)
string(FIND "${_hbprobe_video_device_h_contents}" "tud_video_n_still_frame_xfer"
       _hbprobe_still_header_marker)
if(_hbprobe_still_marker EQUAL -1 OR
   _hbprobe_still_video_marker EQUAL -1 OR
   _hbprobe_still_header_marker EQUAL -1)
    execute_process(
        COMMAND git -c core.autocrlf=false apply --recount --whitespace=nowarn
                ${_hbprobe_apply_directory_arg} "${_hbprobe_still_patch}"
        WORKING_DIRECTORY "${_hbprobe_apply_working_directory}"
        RESULT_VARIABLE _hbprobe_still_patch_result
        OUTPUT_VARIABLE _hbprobe_still_patch_stdout
        ERROR_VARIABLE _hbprobe_still_patch_stderr
    )
    if(NOT _hbprobe_still_patch_result EQUAL 0)
        message(FATAL_ERROR
            "Failed to apply TinyUSB UVC Method 2 still patch:\n"
            "${_hbprobe_still_patch_stdout}${_hbprobe_still_patch_stderr}")
    endif()
    file(READ "${_hbprobe_video_h}" _hbprobe_video_h_contents)
    file(READ "${_hbprobe_video_device_h}" _hbprobe_video_device_h_contents)
    file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
    string(FIND "${_hbprobe_video_device_contents}" "HBPROBE_UVC_METHOD2_STILL"
           _hbprobe_still_marker)
    string(FIND "${_hbprobe_video_h_contents}" "video_still_probe_and_commit_control_t"
           _hbprobe_still_video_marker)
    string(FIND "${_hbprobe_video_device_h_contents}" "tud_video_n_still_frame_xfer"
           _hbprobe_still_header_marker)
    if(_hbprobe_still_marker EQUAL -1 OR
       _hbprobe_still_video_marker EQUAL -1 OR
       _hbprobe_still_header_marker EQUAL -1)
        message(FATAL_ERROR
            "TinyUSB UVC Method 2 still patch command succeeded but required markers are missing; patch was skipped or only partially applied")
    endif()
    message(STATUS "Applied HBProbe TinyUSB UVC Method 2 still support patch")
endif()

# Keep this fourth patch ordered after H.264, Bulk, and Method 2 still support:
# its hunks intentionally use the fully composed video_device.c as their base.
file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
# `_frame_size_matches_format()` was introduced by the multi-format
# YUY2/MJPEG stability revision of this final patch.  Do not use the older
# HBPROBE_UVC_PROBE_RANGES marker here: a tree carrying the previous Probe-only
# revision also has that marker and would otherwise silently skip this upgrade.
string(FIND "${_hbprobe_video_device_contents}"
       "static bool _frame_size_matches_format("
       _hbprobe_multiformat_marker)
string(FIND "${_hbprobe_video_device_contents}" "HBPROBE_UVC_PROBE_RANGES"
       _hbprobe_legacy_probe_ranges_marker)
string(FIND "${_hbprobe_video_device_contents}" "param->bPreferedVersion = 0;"
       _hbprobe_h264_legacy_fields_marker)
if(_hbprobe_multiformat_marker EQUAL -1 AND
   NOT _hbprobe_legacy_probe_ranges_marker EQUAL -1)
    # The final patch replaces the previous Probe-only patch and overlaps its
    # hunks, so applying it on top is not safe.  Fail before git apply instead
    # of either silently accepting the old revision or leaving an ambiguous
    # patch-context error.  Re-resolving the managed component gives CMake the
    # pristine base on which the ordered patch series is replayable.
    message(FATAL_ERROR
        "Outdated TinyUSB UVC Probe-ranges patch detected. The required multi-format stability revision was not applied. Remove/re-resolve managed_components/espressif__tinyusb, then configure again so the HBProbe patch series can replay from its pristine base.")
endif()
if(_hbprobe_multiformat_marker EQUAL -1 OR
   _hbprobe_h264_legacy_fields_marker EQUAL -1)
    execute_process(
        COMMAND git -c core.autocrlf=false apply --recount --whitespace=nowarn
                ${_hbprobe_apply_directory_arg} "${_hbprobe_probe_ranges_patch}"
        WORKING_DIRECTORY "${_hbprobe_apply_working_directory}"
        RESULT_VARIABLE _hbprobe_probe_ranges_patch_result
        OUTPUT_VARIABLE _hbprobe_probe_ranges_patch_stdout
        ERROR_VARIABLE _hbprobe_probe_ranges_patch_stderr
    )
    if(NOT _hbprobe_probe_ranges_patch_result EQUAL 0)
        message(FATAL_ERROR
            "Failed to apply TinyUSB UVC multi-format stability patch:\n"
            "${_hbprobe_probe_ranges_patch_stdout}${_hbprobe_probe_ranges_patch_stderr}")
    endif()
    file(READ "${_hbprobe_video_device_c}" _hbprobe_video_device_contents)
    string(FIND "${_hbprobe_video_device_contents}"
           "static bool _frame_size_matches_format("
           _hbprobe_multiformat_marker)
    string(FIND "${_hbprobe_video_device_contents}" "param->bPreferedVersion = 0;"
           _hbprobe_h264_legacy_fields_marker)
    if(_hbprobe_multiformat_marker EQUAL -1 OR
       _hbprobe_h264_legacy_fields_marker EQUAL -1)
        message(FATAL_ERROR
            "TinyUSB UVC multi-format stability patch command succeeded but required markers are missing; patch was skipped or only partially applied")
    endif()
    message(STATUS "Applied HBProbe TinyUSB UVC multi-format stability patch")
endif()

unset(_hbprobe_root)
unset(_hbprobe_video_h)
unset(_hbprobe_video_device_h)
unset(_hbprobe_video_device_c)
unset(_hbprobe_patch)
unset(_hbprobe_bulk_patch)
unset(_hbprobe_still_patch)
unset(_hbprobe_probe_ranges_patch)
unset(_hbprobe_video_h_contents)
unset(_hbprobe_video_device_h_contents)
unset(_hbprobe_video_device_contents)
unset(_hbprobe_h264_marker)
unset(_hbprobe_h264_header_marker)
unset(_hbprobe_h264_device_marker)
unset(_hbprobe_bulk_payload_marker)
unset(_hbprobe_still_marker)
unset(_hbprobe_still_video_marker)
unset(_hbprobe_still_header_marker)
unset(_hbprobe_multiformat_marker)
unset(_hbprobe_legacy_probe_ranges_marker)
unset(_hbprobe_h264_legacy_fields_marker)
unset(_hbprobe_git_root_result)
unset(_hbprobe_git_root)
unset(_hbprobe_git_prefix)
unset(_hbprobe_apply_working_directory)
unset(_hbprobe_apply_directory_arg)
unset(_hbprobe_patch_result)
unset(_hbprobe_patch_stdout)
unset(_hbprobe_patch_stderr)
unset(_hbprobe_bulk_patch_result)
unset(_hbprobe_bulk_patch_stdout)
unset(_hbprobe_bulk_patch_stderr)
unset(_hbprobe_still_patch_result)
unset(_hbprobe_still_patch_stdout)
unset(_hbprobe_still_patch_stderr)
unset(_hbprobe_probe_ranges_patch_result)
unset(_hbprobe_probe_ranges_patch_stdout)
unset(_hbprobe_probe_ranges_patch_stderr)
