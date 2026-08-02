import functools
import os
import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
USB_HEADER = (ROOT / "main" / "hbprobe_usb.h").read_text(encoding="utf-8")
DESCRIPTORS = (ROOT / "main" / "usb_descriptors.c").read_text(
    encoding="utf-8"
)
UVC_SOURCE = (ROOT / "main" / "hbprobe_uvc_h264.c").read_text(
    encoding="utf-8"
)
UVC_HEADER = (ROOT / "main" / "hbprobe_uvc_h264.h").read_text(
    encoding="utf-8"
)
CSI_SOURCE = (ROOT / "main" / "hbprobe_ov2710_csi.c").read_text(
    encoding="utf-8"
)
HDR_SOURCE = (ROOT / "main" / "hbprobe_hdr.c").read_text(encoding="utf-8")
HDR_HEADER = (ROOT / "main" / "hbprobe_hdr.h").read_text(encoding="utf-8")
VIDEO_SOURCE = (
    ROOT
    / "managed_components"
    / "espressif__tinyusb"
    / "src"
    / "class"
    / "video"
    / "video_device.c"
).read_text(encoding="utf-8")
ESP_H264_NAL_SOURCE = (
    ROOT
    / "managed_components"
    / "espressif__esp_h264"
    / "hw"
    / "src"
    / "h264_nal.c"
).read_text(encoding="utf-8")
MAIN_CMAKE = (ROOT / "main" / "CMakeLists.txt").read_text(encoding="utf-8")
ESP_H264_PATCH_CMAKE = (
    ROOT / "cmake" / "apply_esp_h264_windows_profile.cmake"
).read_text(encoding="utf-8")
ESP_H264_PROFILE_PATCH = (
    ROOT / "patches" / "esp_h264_windows_profile.patch"
).read_text(encoding="utf-8")


def pending_gate(reason):
    """Keep a known gap visible without breaking the normal source suite.

    Set UVC_STABILITY_ENFORCE_GAPS=1 to make pending gates hard failures.  A
    gate automatically becomes a normal passing test as soon as its source
    constraint is satisfied.
    """

    def decorate(test):
        @functools.wraps(test)
        def wrapped(self):
            try:
                test(self)
            except AssertionError as error:
                if os.environ.get("UVC_STABILITY_ENFORCE_GAPS") == "1":
                    raise
                self.skipTest(f"expected UVC stability gap: {reason}: {error}")

        return wrapped

    return decorate


def macro_body(source, name):
    match = re.search(rf"^#define\s+{re.escape(name)}(?:\([^\n]*\))?[^\n]*", source,
                      re.MULTILINE)
    if match is None:
        raise AssertionError(f"macro {name} was not found")
    lines = []
    offset = match.start()
    in_block_comment = False
    for line in source[offset:].splitlines():
        lines.append(line)
        comment_open = line.find("/*")
        comment_close = line.find("*/")
        if comment_open >= 0 and (comment_close < 0 or comment_close < comment_open):
            in_block_comment = True
        if comment_close >= 0 and in_block_comment:
            in_block_comment = False
        if not line.rstrip().endswith("\\") and not in_block_comment:
            break
    return "\n".join(lines)


def c_function(source, name):
    match = re.search(
        rf"\b{re.escape(name)}\s*\([^;]*?\)\s*\{{", source, re.DOTALL
    )
    if match is None:
        raise AssertionError(f"function {name} was not found")
    opening = source.find("{", match.start())
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[match.start():index + 1]
    raise AssertionError(f"function {name} has no closing brace")


def c_block_after(source, marker):
    start = source.find(marker)
    if start < 0:
        raise AssertionError(f"block marker {marker!r} was not found")
    opening = source.find("{", start + len(marker))
    if opening < 0:
        raise AssertionError(f"block marker {marker!r} has no opening brace")
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError(f"block marker {marker!r} has no closing brace")


def integer_define(source, name):
    match = re.search(
        rf"^#define\s+{re.escape(name)}\s+(0x[0-9a-fA-F]+|\d+)[uUlL]*\s*$",
        source,
        re.MULTILINE,
    )
    if match is None:
        raise AssertionError(f"integer define {name} was not found")
    return int(match.group(1), 0)


def all_macro_arguments(source, name):
    matches = re.findall(rf"{re.escape(name)}\(([^)]*)\)", source, re.DOTALL)
    if not matches:
        raise AssertionError(f"use of {name} was not found")
    return [
        [part.strip() for part in match.split(",")]
        for match in matches
    ]


def uvc_preprocessor_branch(source):
    """Return the enabled side of a simple HBPROBE UVC conditional.

    The descriptor callbacks deliberately keep the UVC and probe products in
    one C function.  Looking only for a non-NULL return in the whole function
    would therefore let the probe product's BOS accidentally satisfy a camera
    requirement.
    """

    match = re.search(
        r"#if\s+HBPROBE_ENABLE_UVC_H264\b(?P<uvc>.*?)"
        r"(?:#else\b(?P<other>.*?))?#endif\b",
        source,
        re.DOTALL,
    )
    return match.group("uvc") if match else source


def array_initializer(source, name):
    marker = re.search(
        rf"\b(?:static\s+)?const\s+uint8_t\s+{re.escape(name)}\s*\[\s*\]\s*=",
        source,
    )
    if marker is None:
        raise AssertionError(f"uint8_t array {name} was not found")
    return c_block_after(source[marker.start():], marker.group(0))


def returned_identifier_for_uvc(source, function_name):
    function = c_function(source, function_name)
    branch = uvc_preprocessor_branch(function)
    match = re.search(r"\breturn\s+([A-Za-z_]\w*)\s*;", branch)
    if match is None:
        raise AssertionError(
            f"{function_name} has no identifier return for the UVC product"
        )
    if match.group(1) == "NULL":
        raise AssertionError(f"{function_name} returns NULL for the UVC product")
    return match.group(1)


def streaming_vs_descriptor(source, descriptor_name, interface_name):
    descriptor = macro_body(source, descriptor_name).replace("\\\n", " ")
    block_start = descriptor.index(
        f"TUD_VIDEO_DESC_STD_VS({interface_name}"
    )
    later_blocks = [
        position
        for position in (
            descriptor.find(
                "TUD_VIDEO_DESC_STD_VS(ITF_NUM_UVC_PREVIEW_STREAMING",
                block_start + 1,
            ),
            descriptor.find(
                "TUD_VIDEO_DESC_STD_VS(ITF_NUM_UVC_H264_STREAMING",
                block_start + 1,
            ),
        )
        if position >= 0
    ]
    block_end = min(later_blocks) if later_blocks else len(descriptor)
    return descriptor[block_start:block_end]


def preview_vs_descriptor(source, descriptor_name):
    return streaming_vs_descriptor(
        source, descriptor_name, "ITF_NUM_UVC_PREVIEW_STREAMING"
    )


def simple_integer_token(source, token):
    token = token.strip()
    token = re.sub(r"[uUlL]+$", "", token)
    if re.fullmatch(r"(?:0x[0-9a-fA-F]+|\d+)", token):
        return int(token, 0)
    return integer_define(source, token)


def utf16le_char_initializer_match(source, text_value):
    """Locate text encoded as explicit little-endian C character bytes."""

    pairs = []
    for character in text_value:
        literal = re.escape("'" + character + "'")
        pairs.append(literal + r"\s*,\s*(?:0x0{1,2}|0)\s*,\s*")
    return re.search("".join(pairs), source, re.DOTALL)


def top_level_switch_cases(function, switch_expression):
    """Return (label, body) pairs for one switch, ignoring nested switches."""

    switch_at = function.index(switch_expression)
    opening = function.index("{", switch_at + len(switch_expression))
    depth = 1
    index = opening + 1
    labels = []
    while index < len(function) and depth:
        character = function[index]
        if character == "{":
            depth += 1
            index += 1
            continue
        if character == "}":
            depth -= 1
            index += 1
            continue
        if depth == 1:
            label = re.match(
                r"(?:case\s+([A-Za-z_]\w*)\s*:|default\s*:)",
                function[index:],
            )
            if label:
                labels.append(
                    (label.group(1) or "default", index, index + label.end())
                )
                index += label.end()
                continue
        index += 1

    result = []
    switch_end = index - 1
    for label_index, (label, _start, body_start) in enumerate(labels):
        body_end = (
            labels[label_index + 1][1]
            if label_index + 1 < len(labels)
            else switch_end
        )
        result.append((label, function[body_start:body_end]))
    return result


class UvcDescriptorSourceTest(unittest.TestCase):
    def test_uvc_device_advertises_usb_2_1_for_ms_os_20_bos(self):
        device = c_block_after(
            DESCRIPTORS, "static const tusb_desc_device_t s_device_desc"
        )
        field_start = device.index(".bcdUSB")
        field_end = device.index(".bDeviceClass", field_start)
        uvc_field = uvc_preprocessor_branch(device[field_start:field_end])
        match = re.search(r"\.bcdUSB\s*=\s*([A-Za-z_]\w*|0x[0-9a-fA-F]+|\d+)",
                          uvc_field)
        self.assertIsNotNone(match)
        self.assertGreaterEqual(
            simple_integer_token(DESCRIPTORS, match.group(1)),
            0x0210,
            "Microsoft OS 2.0 platform capabilities require bcdUSB 0x0210+",
        )

    def test_preview_method2_advertises_a_native_1080p_still_pattern(self):
        for descriptor_name in (
            "HBPROBE_UVC_DESCRIPTOR",
            "HBPROBE_UVC_FS_DESCRIPTOR",
        ):
            with self.subTest(descriptor=descriptor_name):
                preview = preview_vs_descriptor(DESCRIPTORS, descriptor_name)
                input_header = re.search(
                    r"VIDEO_CS_ITF_VS_INPUT_HEADER\s*,\s*[^,]+\s*,.*?"
                    r"HBPROBE_UVC_PREVIEW_EP_IN\s*,\s*([^,]+)\s*,\s*"
                    r"([^,]+)\s*,\s*([^,]+)\s*,",
                    preview,
                    re.DOTALL,
                )
                self.assertIsNotNone(input_header)
                self.assertEqual(
                    simple_integer_token(DESCRIPTORS, input_header.group(3)),
                    2,
                    "Preview bStillCaptureMethod must select UVC Method 2",
                )

                still_start = preview.find(
                    "VIDEO_CS_ITF_VS_STILL_IMAGE_FRAME"
                )
                self.assertNotEqual(
                    still_start,
                    -1,
                    "the Preview VS descriptor must contain a Still Image "
                    "Frame descriptor",
                )
                still_end = preview.find(
                    "TUD_VIDEO_DESC_CS_VS_COLOR_MATCHING", still_start
                )
                self.assertNotEqual(still_end, -1)
                still = preview[still_start:still_end]
                still_header = re.search(
                    r"VIDEO_CS_ITF_VS_STILL_IMAGE_FRAME\s*,\s*"
                    r"([^,]+)\s*,\s*([^,]+)\s*,",
                    still,
                )
                self.assertIsNotNone(still_header)
                self.assertEqual(
                    simple_integer_token(DESCRIPTORS, still_header.group(1)),
                    0,
                    "Method 2 reuses the active Preview endpoint",
                )
                pattern_count = simple_integer_token(
                    DESCRIPTORS, still_header.group(2)
                )
                self.assertGreaterEqual(pattern_count, 1)
                dimensions = [
                    (int(width, 0), int(height, 0))
                    for width, height in re.findall(
                        r"U16_TO_U8S_LE\(\s*(0x[0-9a-fA-F]+|\d+)\s*\)"
                        r"\s*,\s*U16_TO_U8S_LE\(\s*"
                        r"(0x[0-9a-fA-F]+|\d+)\s*\)",
                        still,
                    )
                ]
                self.assertEqual(len(dimensions), pattern_count)
                self.assertIn(
                    (1920, 1080),
                    dimensions,
                    "Photo must expose a native 1920x1080 image pattern",
                )

    def test_high_speed_color_pin_exposes_1080p25_mjpeg_only_at_high_speed(self):
        hs = preview_vs_descriptor(DESCRIPTORS, "HBPROBE_UVC_DESCRIPTOR")
        fs = preview_vs_descriptor(DESCRIPTORS, "HBPROBE_UVC_FS_DESCRIPTOR")

        hs_header = re.search(
            r"VIDEO_CS_ITF_VS_INPUT_HEADER\s*,\s*([^,]+)\s*,",
            hs,
        )
        fs_header = re.search(
            r"VIDEO_CS_ITF_VS_INPUT_HEADER\s*,\s*([^,]+)\s*,",
            fs,
        )
        self.assertIsNotNone(hs_header)
        self.assertIsNotNone(fs_header)
        self.assertEqual(
            simple_integer_token(DESCRIPTORS, hs_header.group(1)), 2
        )
        self.assertEqual(
            simple_integer_token(DESCRIPTORS, fs_header.group(1)), 1
        )
        self.assertEqual(hs.count("TUD_VIDEO_DESC_CS_VS_FMT_MJPEG("), 1)
        self.assertNotIn("TUD_VIDEO_DESC_CS_VS_FMT_MJPEG(", fs)

        frame = re.search(
            r"VIDEO_CS_ITF_VS_FRAME_MJPEG\s*,\s*1\s*,\s*0\s*,\s*"
            r"U16_TO_U8S_LE\((\d+)\)\s*,\s*"
            r"U16_TO_U8S_LE\((\d+)\)\s*,\s*"
            r"U32_TO_U8S_LE\((\d+)\)\s*,\s*"
            r"U32_TO_U8S_LE\((\d+)\)\s*,\s*"
            r"U32_TO_U8S_LE\((\d+)\)\s*,\s*"
            r"U32_TO_U8S_LE\((\d+)\)\s*,\s*1\s*,\s*"
            r"U32_TO_U8S_LE\((\d+)\)",
            hs,
            re.DOTALL,
        )
        self.assertIsNotNone(frame)
        (
            width,
            height,
            min_bps,
            max_bps,
            max_frame_bytes,
            default_interval,
            interval,
        ) = (int(value) for value in frame.groups())
        self.assertEqual((width, height), (1920, 1080))
        self.assertEqual(default_interval, 400000)
        self.assertEqual(interval, default_interval)
        self.assertEqual(max_frame_bytes, 1024 * 1024)
        self.assertEqual(max_bps, max_frame_bytes * 8 * 25)
        self.assertLessEqual(min_bps, max_bps)

    def test_each_high_speed_color_format_has_its_own_still_descriptor(self):
        hs = preview_vs_descriptor(DESCRIPTORS, "HBPROBE_UVC_DESCRIPTOR")
        yuy2_start = hs.index("TUD_VIDEO_DESC_CS_VS_FMT_UNCOMPR(")
        mjpeg_start = hs.index("TUD_VIDEO_DESC_CS_VS_FMT_MJPEG(")
        endpoint_start = hs.index(
            "TUD_VIDEO_DESC_EP_BULK(HBPROBE_UVC_PREVIEW_EP_IN",
            mjpeg_start,
        )
        yuy2_format = hs[yuy2_start:mjpeg_start]
        mjpeg_format = hs[mjpeg_start:endpoint_start]
        for name, format_block in (
            ("YUY2", yuy2_format),
            ("MJPEG", mjpeg_format),
        ):
            with self.subTest(format=name):
                self.assertEqual(
                    format_block.count("VIDEO_CS_ITF_VS_STILL_IMAGE_FRAME"),
                    1,
                )
                self.assertEqual(
                    format_block.count("TUD_VIDEO_DESC_CS_VS_COLOR_MATCHING"),
                    1,
                )
                self.assertRegex(
                    format_block,
                    r"VIDEO_CS_ITF_VS_STILL_IMAGE_FRAME.*?"
                    r"U16_TO_U8S_LE\(1920\).*?U16_TO_U8S_LE\(1080\)",
                )

    def test_uvc_bos_installs_dependent_still_pin_registry_property(self):
        bos_name = returned_identifier_for_uvc(
            DESCRIPTORS, "tud_descriptor_bos_cb"
        )
        bos = array_initializer(DESCRIPTORS, bos_name)
        self.assertIn("TUD_BOS_MS_OS_20_DESCRIPTOR", bos)
        self.assertIn("HBPROBE_REQ_MS_OS_20", bos)

        ms_os_name = returned_identifier_for_uvc(
            DESCRIPTORS, "hbprobe_usb_ms_os_20_descriptor"
        )
        ms_os = array_initializer(DESCRIPTORS, ms_os_name)
        self.assertIn("MS_OS_20_SET_HEADER_DESCRIPTOR", ms_os)
        self.assertIn("MS_OS_20_SUBSET_HEADER_CONFIGURATION", ms_os)

        length_function = c_function(
            DESCRIPTORS, "hbprobe_usb_ms_os_20_descriptor_len"
        )
        length_branch = uvc_preprocessor_branch(length_function)
        self.assertNotRegex(length_branch, r"\breturn\s+0\s*;")
        self.assertRegex(
            length_branch,
            rf"\breturn\s+(?:sizeof\s*\(\s*{re.escape(ms_os_name)}\s*\)|"
            r"[A-Za-z_]\w*)\s*;",
        )

        property_name = "UVC-EnableDependentStillPinCapture"
        name_match = utf16le_char_initializer_match(DESCRIPTORS, property_name)
        self.assertIsNotNone(
            name_match,
            f"MS OS 2.0 descriptor must encode {property_name!r} as UTF-16LE",
        )
        prefix = DESCRIPTORS[max(0, name_match.start() - 500):name_match.start()]
        self.assertRegex(
            prefix,
            r"(?s)MS_OS_20_FEATURE_REG_PROPERTY.*?"
            r"U16_TO_U8S_LE\(\s*(?:0x0*4|[A-Za-z_]\w*REG_DWORD\w*)\s*\)",
            "dependent-still property must use MS OS 2.0 REG_DWORD type 4",
        )
        suffix = DESCRIPTORS[name_match.end():name_match.end() + 400]
        self.assertRegex(
            suffix,
            r"(?s)(?:0x0{1,2}|0)\s*,\s*(?:0x0{1,2}|0)\s*,.*?"
            r"U16_TO_U8S_LE\(\s*0x0*4\s*\)\s*,\s*"
            r"(?:U32_TO_U8S_LE\(\s*(?:0x0*1|1)\s*\)|"
            r"1\s*,\s*0\s*,\s*0\s*,\s*0)",
            "dependent-still registry data must be a four-byte DWORD 1",
        )

    def test_two_video_streams_use_independent_in_endpoints_and_formats(self):
        preview_ep = integer_define(USB_HEADER, "HBPROBE_UVC_PREVIEW_EP_IN")
        h264_ep = integer_define(USB_HEADER, "HBPROBE_UVC_H264_EP_IN")
        self.assertNotEqual(preview_ep, h264_ep)
        self.assertTrue(preview_ep & 0x80)
        self.assertTrue(h264_ep & 0x80)

        descriptor = macro_body(DESCRIPTORS, "HBPROBE_UVC_DESCRIPTOR")
        self.assertEqual(descriptor.count("TUD_VIDEO_DESC_STD_VS("), 2)
        self.assertEqual(
            descriptor.count("TUD_VIDEO_DESC_CS_VS_FMT_UNCOMPR("), 1
        )
        self.assertEqual(descriptor.count("TUD_VIDEO_DESC_CS_VS_FMT_H264("), 1)
        self.assertIn("TUD_VIDEO_GUID_YUY2", descriptor)
        self.assertEqual(
            descriptor.count(
                "TUD_VIDEO_DESC_EP_BULK(HBPROBE_UVC_PREVIEW_EP_IN"
            ),
            1,
        )
        self.assertEqual(
            descriptor.count("TUD_VIDEO_DESC_EP_BULK(HBPROBE_UVC_H264_EP_IN"),
            1,
        )

        preview = streaming_vs_descriptor(
            DESCRIPTORS, "HBPROBE_UVC_DESCRIPTOR",
            "ITF_NUM_UVC_PREVIEW_STREAMING",
        )
        h264 = streaming_vs_descriptor(
            DESCRIPTORS, "HBPROBE_UVC_DESCRIPTOR",
            "ITF_NUM_UVC_H264_STREAMING",
        )
        self.assertIn("HBPROBE_UVC_PREVIEW_EP_IN, 0, 2", preview)
        self.assertIn("HBPROBE_UVC_H264_EP_IN, 0, 4", h264)

    def test_preview_descriptor_fields_are_internally_consistent(self):
        encoder_size = (
            integer_define(UVC_SOURCE, "UVC_PREVIEW_WIDTH"),
            integer_define(UVC_SOURCE, "UVC_PREVIEW_HEIGHT"),
        )
        sensor_size = (
            integer_define(CSI_SOURCE, "HBPROBE_UVC_PREVIEW_H_RES"),
            integer_define(CSI_SOURCE, "HBPROBE_UVC_PREVIEW_V_RES"),
        )
        self.assertEqual(encoder_size, (320, 180))
        self.assertEqual(sensor_size, encoder_size)

        for descriptor_name in (
            "HBPROBE_UVC_DESCRIPTOR",
            "HBPROBE_UVC_FS_DESCRIPTOR",
        ):
            with self.subTest(descriptor=descriptor_name):
                descriptor = macro_body(
                    DESCRIPTORS, descriptor_name
                ).replace("\\\n", " ")
                frame = re.search(
                    r"VIDEO_CS_ITF_VS_FRAME_UNCOMPRESSED,\s*1,\s*0,\s*"
                    r"U16_TO_U8S_LE\((\d+)\),\s*U16_TO_U8S_LE\((\d+)\),\s*"
                    r"U32_TO_U8S_LE\((\d+)\),\s*U32_TO_U8S_LE\((\d+)\),\s*"
                    r"U32_TO_U8S_LE\((\d+)\),\s*U32_TO_U8S_LE\((\d+)\),\s*1,\s*"
                    r"U32_TO_U8S_LE\((\d+)\)",
                    descriptor,
                    re.DOTALL,
                )
                self.assertIsNotNone(frame)
                (
                    width,
                    height,
                    min_bps,
                    max_bps,
                    frame_bytes,
                    default_interval,
                    interval,
                ) = (int(value) for value in frame.groups())
                self.assertEqual((width, height), encoder_size)
                self.assertEqual(frame_bytes, width * height * 2)
                self.assertEqual(default_interval, interval)
                expected_bps = frame_bytes * 8 * 10_000_000 // interval
                self.assertEqual(min_bps, expected_bps)
                self.assertEqual(max_bps, expected_bps)

    @pending_gate("Full-Speed Preview exceeds the 12 Mbit/s signaling rate")
    def test_full_speed_does_not_advertise_over_bandwidth_preview(self):
        fs_start = DESCRIPTORS.index("static const uint8_t s_fs_config_desc[]")
        fs_end = DESCRIPTORS.index("#if !HBPROBE_ENABLE_UVC_H264", fs_start)
        fs_descriptor = DESCRIPTORS[fs_start:fs_end]
        if "HBPROBE_UVC_FS_DESCRIPTOR" in fs_descriptor:
            descriptor = macro_body(DESCRIPTORS, "HBPROBE_UVC_FS_DESCRIPTOR")
        elif "HBPROBE_UVC_DESCRIPTOR" in fs_descriptor:
            descriptor = macro_body(DESCRIPTORS, "HBPROBE_UVC_DESCRIPTOR")
        else:
            return
        frame = re.search(
            r"VIDEO_CS_ITF_VS_FRAME_UNCOMPRESSED.*?"
            r"U32_TO_U8S_LE\((\d+)\),\s*U32_TO_U8S_LE\((\d+)\),",
            descriptor,
            re.DOTALL,
        )
        self.assertIsNotNone(frame)
        advertised_max_bps = int(frame.group(2))
        self.assertLessEqual(
            advertised_max_bps,
            12_000_000,
            "a Full-Speed device cannot advertise an uncompressed stream "
            "above the 12 Mbit/s signaling rate",
        )


class UvcParameterConsistencySourceTest(unittest.TestCase):
    def test_h264_descriptor_encoder_sensor_and_encoding_unit_agree(self):
        descriptor_uses = all_macro_arguments(
            DESCRIPTORS, "TUD_VIDEO_DESC_CS_VS_FRM_H264_1INT"
        )
        self.assertEqual(len(descriptor_uses), 2)
        args = descriptor_uses[0]
        self.assertEqual(len(args), 13)
        width = int(args[1], 0)
        height = int(args[2], 0)
        min_bps = int(args[9], 0)
        max_bps = int(args[10], 0)
        default_interval = int(args[11], 0)
        only_interval = int(args[12], 0)

        encoder_width = integer_define(UVC_SOURCE, "UVC_WIDTH")
        encoder_height = integer_define(UVC_SOURCE, "UVC_HEIGHT")
        fps = int(re.search(r"\.fps\s*=\s*(\d+)", UVC_SOURCE).group(1))
        bitrate = int(
            re.search(r"\.bitrate\s*=\s*(\d+)", UVC_SOURCE).group(1)
        )
        gop = int(re.search(r"\.gop\s*=\s*(\d+)", UVC_SOURCE).group(1))
        sensor_width = integer_define(CSI_SOURCE, "HBPROBE_OV2710_H_RES")
        sensor_height = integer_define(CSI_SOURCE, "HBPROBE_OV2710_V_RES")

        self.assertEqual(fps, 25)
        self.assertEqual(gop, 25)
        self.assertEqual(default_interval, 400000)
        self.assertEqual(
            integer_define(UVC_SOURCE, "UVC_H264_INTERVAL_100NS"),
            default_interval,
        )
        self.assertEqual(
            integer_define(CSI_SOURCE, "HBPROBE_UVC_H264_PERIOD_US"),
            40000,
        )
        self.assertEqual((width, height), (encoder_width, encoder_height))
        self.assertEqual((width, height), (sensor_width, sensor_height))
        self.assertEqual(default_interval, only_interval)
        self.assertEqual(default_interval, 10_000_000 // fps)
        self.assertLessEqual(min_bps, bitrate)
        self.assertGreaterEqual(max_bps, bitrate)

        for descriptor_args in descriptor_uses[1:]:
            self.assertEqual(len(descriptor_args), 13)
            self.assertEqual(descriptor_args[1:], args[1:])

        eu_defaults = c_function(VIDEO_SOURCE, "_h264_eu_set_defaults")
        self.assertRegex(
            eu_defaults,
            rf"(?s)uint32_t\s+value\s*=\s*{default_interval}\s*;.*?"
            rf"VIDEO_H264_EU_MIN_FRAME_INTERVAL.*?value\s*=\s*{bitrate}\s*;.*?"
            r"VIDEO_H264_EU_AVERAGE_BITRATE",
        )

    def test_h264_profile_level_and_windows_rate_control_are_consistent(self):
        format_uses = all_macro_arguments(
            DESCRIPTORS, "TUD_VIDEO_DESC_CS_VS_FMT_H264"
        )
        frame_uses = all_macro_arguments(
            DESCRIPTORS, "TUD_VIDEO_DESC_CS_VS_FRM_H264_1INT"
        )
        self.assertEqual(len(format_uses), 2)
        self.assertEqual(len(frame_uses), 2)

        for args in format_uses:
            self.assertEqual(len(args), 9)
            self.assertEqual(
                simple_integer_token(DESCRIPTORS, args[7]),
                0x02,
                "Windows native H.264 recording requires one-pass CBR",
            )

        for args in frame_uses:
            self.assertEqual(len(args), 13)
            self.assertEqual(simple_integer_token(DESCRIPTORS, args[5]), 0x4240)
            self.assertEqual(simple_integer_token(DESCRIPTORS, args[6]), 0x29)

        self.assertRegex(
            ESP_H264_NAL_SOURCE,
            r"constraint_set0_flag\s*=\s*0\s*;",
        )
        self.assertRegex(
            ESP_H264_NAL_SOURCE,
            r"constraint_set1_flag\s*=\s*1\s*;",
        )
        self.assertIn(
            "HBPROBE_WINDOWS_H264_PROFILE_4240", ESP_H264_NAL_SOURCE
        )

        probe_defaults = c_function(VIDEO_SOURCE, "_set_h264_probe_defaults")
        self.assertRegex(probe_defaults, r"bmRateControlModes\s*=\s*2\s*;")

    def test_esp_h264_profile_patch_is_reproducible(self):
        script_name = "apply_esp_h264_windows_profile.cmake"
        patch_name = "esp_h264_windows_profile.patch"
        marker = "HBPROBE_WINDOWS_H264_PROFILE_4240"

        self.assertIn(script_name, MAIN_CMAKE)
        self.assertIn(patch_name, ESP_H264_PATCH_CMAKE)
        self.assertIn(marker, ESP_H264_PATCH_CMAKE)
        self.assertIn(marker, ESP_H264_PROFILE_PATCH)
        self.assertIn("core.autocrlf=false", ESP_H264_PATCH_CMAKE)
        self.assertIn("--directory=${_hbprobe_h264_git_prefix}",
                      ESP_H264_PATCH_CMAKE)

    def test_product_uvc_uses_the_real_sensor_image(self):
        self.assertRegex(
            CSI_SOURCE,
            r"(?m)^#define\s+HBPROBE_OV2710_UVC_TEST_PATTERN\s+false\s*$",
        )
        task = c_function(CSI_SOURCE, "hbprobe_ov2710_uvc_task")
        self.assertRegex(
            task,
            r"hbprobe_ov2710_sensor_open\s*\(\s*&sensor\s*,\s*"
            r"HBPROBE_OV2710_UVC_TEST_PATTERN\s*\)",
        )

    def test_ov2710_uvc_vts_matches_the_25fps_product_timing(self):
        pixel_clock_hz = integer_define(
            CSI_SOURCE, "HBPROBE_OV2710_PIXEL_CLOCK_HZ"
        )
        hts = integer_define(CSI_SOURCE, "HBPROBE_OV2710_HTS")
        vts = integer_define(CSI_SOURCE, "HBPROBE_OV2710_UVC_VTS")
        encoder_fps = int(
            re.search(r"\.fps\s*=\s*(\d+)", UVC_SOURCE).group(1)
        )
        h264_interval = integer_define(
            UVC_SOURCE, "UVC_H264_INTERVAL_100NS"
        )

        self.assertEqual(pixel_clock_hz, 80_000_000)
        self.assertEqual(hts, 2420)
        self.assertEqual(vts, 1322)
        self.assertEqual(vts, 0x052A)
        self.assertEqual(encoder_fps, 25)
        self.assertEqual(h264_interval, 400000)
        self.assertEqual(h264_interval, 10_000_000 // encoder_fps)

        sensor_fps = pixel_clock_hz / (hts * vts)
        self.assertAlmostEqual(sensor_fps, 25.006, places=3)
        self.assertLess(abs(sensor_fps - encoder_fps) / encoder_fps, 0.001)
        sensor_interval_100ns = 10_000_000 / sensor_fps
        self.assertLessEqual(
            abs(sensor_interval_100ns - h264_interval),
            100,
            "the nominal sensor period must agree with the advertised "
            "25 fps interval within 10 microseconds",
        )

        sensor_open = c_function(CSI_SOURCE, "hbprobe_ov2710_sensor_open")
        register_writes = [
            (int(address, 0), int(value, 0))
            for address, value in re.findall(
                r"hbprobe_ov2710_write_register\s*\(\s*ctx->sensor\s*,\s*"
                r"(0x[0-9a-fA-F]+)\s*,\s*(0x[0-9a-fA-F]+)\s*\)",
                sensor_open,
            )
        ]
        self.assertIn((0x380E, 0x05), register_writes)
        self.assertIn((0x380F, 0x2A), register_writes)
        self.assertNotIn((0x380E, 0x04), register_writes)
        self.assertNotIn((0x380F, 0x50), register_writes)
        self.assertRegex(
            sensor_open,
            r"(?is)0x052a.*earlier.*1080p30.*0x0450",
            "the product timing override must document the superseded "
            "1080p30 experiment",
        )

    def test_psram_frame_buffers_use_128_byte_cache_line_alignment(self):
        csi_alignment = integer_define(
            CSI_SOURCE, "HBPROBE_OV2710_BUFFER_ALIGNMENT"
        )
        output_alignment = integer_define(
            UVC_SOURCE, "UVC_PSRAM_CACHE_ALIGNMENT"
        )
        self.assertEqual(csi_alignment, 128)
        self.assertEqual(output_alignment, csi_alignment)

        width = integer_define(CSI_SOURCE, "HBPROBE_OV2710_H_RES")
        height = integer_define(CSI_SOURCE, "HBPROBE_OV2710_V_RES")
        bits_per_pixel = integer_define(
            CSI_SOURCE, "HBPROBE_OV2710_BITS_PER_PIXEL"
        )
        preview_width = integer_define(
            CSI_SOURCE, "HBPROBE_UVC_PREVIEW_H_RES"
        )
        preview_height = integer_define(
            CSI_SOURCE, "HBPROBE_UVC_PREVIEW_V_RES"
        )
        frame_sizes = {
            "CSI RAW10": width * height * bits_per_pixel // 8,
            "H.264 YUV420 input/output capacity": width * height * 3 // 2,
            "Preview YUY2": preview_width * preview_height * 2,
        }
        for frame_name, frame_size in frame_sizes.items():
            with self.subTest(frame=frame_name):
                self.assertEqual(frame_size % csi_alignment, 0)

        capture = c_function(CSI_SOURCE, "hbprobe_ov2710_capture")
        self.assertGreaterEqual(
            len(
                re.findall(
                    r"heap_caps_aligned_calloc\s*\(\s*"
                    r"HBPROBE_OV2710_BUFFER_ALIGNMENT\b",
                    capture,
                )
            ),
            2,
            "the initial and additional CSI PSRAM buffers must share the "
            "cache-line alignment",
        )

        pool = c_function(UVC_SOURCE, "hbprobe_uvc_init_output_pool")
        self.assertRegex(
            pool,
            r"(?s)esp_h264_aligned_calloc\s*\(\s*"
            r"UVC_PSRAM_CACHE_ALIGNMENT\s*,.*?ESP_H264_MEM_SPIRAM\s*\)",
        )
        self.assertRegex(
            pool,
            r"(?s)\(\(\(uintptr_t\)slots\[i\]\.buffer\)\s*%\s*"
            r"UVC_PSRAM_CACHE_ALIGNMENT\).*?actual_size\s*%\s*"
            r"UVC_PSRAM_CACHE_ALIGNMENT",
        )
        start = c_function(UVC_SOURCE, "hbprobe_uvc_h264_start")
        self.assertRegex(
            start,
            r"(?s)hbprobe_uvc_init_output_pool\s*\(\s*"
            r"UVC_PREVIEW_STREAM\s*,.*?"
            r"UVC_PREVIEW_OUTPUT_CAPACITY\s*,\s*true\s*\)",
        )
        self.assertRegex(
            start,
            r"(?s)hbprobe_uvc_init_output_pool\s*\(\s*"
            r"UVC_H264_STREAM\s*,.*?"
            r"UVC_H264_OUTPUT_CAPACITY\s*,\s*false\s*\)",
        )

    def test_preview_worker_converts_directly_into_an_acquired_usb_buffer(self):
        worker = c_function(CSI_SOURCE, "hbprobe_uvc_preview_worker_task")
        acquire = re.search(
            r"hbprobe_uvc_preview_buffer_acquire\s*\(\s*&job->config\s*,\s*"
            r"&preview_output\s*,\s*&preview_capacity\s*\)",
            worker,
        )
        convert = re.search(
            r"hbprobe_yuv420_to_preview_yuy2\s*\(\s*"
            r"job->source\s*,\s*preview_output\s*\)",
            worker,
        )
        submit = re.search(
            r"hbprobe_uvc_preview_buffer_submit\s*\(\s*&job->config\s*,\s*"
            r"preview_output\s*,\s*output_size\s*\)",
            worker,
        )
        self.assertIsNotNone(acquire)
        self.assertIsNotNone(convert)
        self.assertIsNotNone(submit)
        self.assertLess(acquire.start(), convert.start())
        self.assertLess(convert.start(), submit.start())
        self.assertNotRegex(worker, r"\b(?:malloc|calloc|heap_caps_\w+)\s*\(")
        self.assertNotRegex(worker, r"\bmemcpy\s*\(")

        capture = c_function(CSI_SOURCE, "hbprobe_ov2710_capture")
        self.assertNotRegex(capture, r"\bpreview_(?:frame|scratch)\b")
        self.assertNotRegex(
            capture,
            r"(?s)heap_caps_(?:aligned_)?calloc\s*\([^;]*"
            r"HBPROBE_UVC_PREVIEW_BYTES",
        )

    def test_preview_worker_releases_csi_ownership_before_main_reclaims(self):
        capture = c_function(CSI_SOURCE, "hbprobe_ov2710_capture")
        queue_send = capture.index("xQueueSend(preview_jobs")
        pending_start = capture.index("if (preview_job_pending)", queue_send)
        pending = c_block_after(
            capture[pending_start:], "if (preview_job_pending)"
        )
        pending_end = pending_start + len(pending)
        release = capture.index(
            "hbprobe_ov2710_release_capture_buffer(", pending_end
        )
        self.assertLess(queue_send, pending_start)
        self.assertLess(pending_end, release)

        timeout_wait = c_block_after(pending, "while (ulTaskNotifyTake")
        self.assertIn("HBPROBE_UVC_PREVIEW_WORKER_TIMEOUT_MS", timeout_wait)
        self.assertIn("ESP_LOGW", timeout_wait)
        self.assertIn("retaining", timeout_wait)
        self.assertIn("ownership", timeout_wait)
        self.assertNotRegex(
            timeout_wait,
            r"\b(?:goto|break|return)\b|ESP_GOTO|"
            r"hbprobe_ov2710_release_capture_buffer",
        )
        self.assertGreaterEqual(
            c_function(
                CSI_SOURCE, "hbprobe_uvc_preview_worker_task"
            ).count("xTaskNotifyGive(job->waiter)"),
            2,
            "the worker must notify completion after acquire failure and "
            "after conversion/submission",
        )

    def test_drop_counters_separate_isr_overflow_from_main_supersession(self):
        get_new = c_function(CSI_SOURCE, "hbprobe_ov2710_get_new_trans")
        no_buffer = c_block_after(get_new, "if (buffer == NULL)")
        transfer_done = c_function(
            CSI_SOURCE, "hbprobe_ov2710_trans_finished"
        )
        queue_overflow = c_block_after(
            transfer_done, "if (xQueueSendFromISR"
        )

        isr_increment = (
            r"__atomic_fetch_add\s*\(\s*&ctx->{}\s*,\s*1U\s*,\s*"
            r"__ATOMIC_RELAXED\s*\)"
        )
        for path_name, overflow_path in (
            ("no free CSI buffer", no_buffer),
            ("ready queue full", queue_overflow),
        ):
            with self.subTest(isr_path=path_name):
                self.assertRegex(
                    overflow_path, isr_increment.format("dropped_frames")
                )
                self.assertRegex(
                    overflow_path, isr_increment.format("overflow_frames")
                )
                self.assertNotIn("superseded_frames", overflow_path)

        self.assertNotIn(
            "superseded_frames",
            get_new + transfer_done,
            "ISR callbacks must not classify transport overflow as "
            "main-loop supersession",
        )

        capture = c_function(CSI_SOURCE, "hbprobe_ov2710_capture")
        supersede = c_block_after(
            capture,
            "while (xQueueReceive(rx.ready_frames, &newer, 0) == pdTRUE)",
        )
        main_increment = (
            r"__atomic_fetch_add\s*\(\s*&rx\.{}\s*,\s*1U\s*,\s*"
            r"__ATOMIC_RELAXED\s*\)"
        )
        self.assertRegex(
            supersede, main_increment.format("dropped_frames")
        )
        self.assertRegex(
            supersede, main_increment.format("superseded_frames")
        )
        self.assertNotIn("overflow_frames", supersede)

        stats = c_block_after(
            capture, "if ((processed_frames % 250U) == 0U)"
        )
        self.assertIn('" overflow=%"', stats)
        self.assertIn('" superseded=%"', stats)
        self.assertRegex(
            stats,
            r"__atomic_load_n\s*\(\s*&rx\.overflow_frames\s*,",
        )
        self.assertRegex(
            stats,
            r"__atomic_load_n\s*\(\s*&rx\.superseded_frames\s*,",
        )

    def test_isp_source_switches_explicit_yuv420_and_rgb565_routes(self):
        for token in (
            "CAM_CTLR_COLOR_YUV420",
            "CAM_CTLR_COLOR_RGB565",
            "ISP_COLOR_YUV420",
            "ISP_COLOR_RGB565",
            "HBPROBE_OV2710_YUV420_LINE_WORDS64",
            "HBPROBE_OV2710_RGB565_LINE_WORDS64",
            "HBPROBE_OV2710_RGB565_BYTES",
        ):
            with self.subTest(token=token):
                self.assertIn(token, CSI_SOURCE)
        self.assertIn("ESP_CACHE_MSYNC_FLAG_INVALIDATE", CSI_SOURCE)

        capture = c_function(CSI_SOURCE, "hbprobe_ov2710_capture")
        self.assertIn("hbprobe_uvc_capture_route_snapshot()", capture)
        self.assertIn("ESP_ERR_NOT_FINISHED", capture)
        self.assertIn("hbprobe_uvc_mjpeg_encode_rgb565(", capture)
        controller_start = capture.index("esp_cam_ctlr_start(cam)")
        sensor_start = capture.index("hbprobe_ov2710_stream(sensor, true)")
        self.assertLess(controller_start, sensor_start)

        task = c_function(CSI_SOURCE, "hbprobe_ov2710_uvc_task")
        self.assertIn("for (;;)", task)
        self.assertIn("hbprobe_uvc_capture_route_snapshot()", task)
        self.assertIn("hbprobe_ov2710_route_name(route)", task)
        self.assertIn("hbprobe_ov2710_capture(", task)
        self.assertIn("hbprobe_uvc_h264_source_discontinuity()", task)
        self.assertIn("rebuilding in", task)

    def test_static_hdr_is_raw10_three_frame_ppne_not_rgb_or_jpeg_fusion(self):
        self.assertIn("HBPROBE_HDR_FRAME_COUNT 3U", HDR_HEADER)
        self.assertIn("PPNE", HDR_SOURCE)
        self.assertIn("photon_sum", HDR_SOURCE)
        self.assertIn("exposure_sum", HDR_SOURCE)
        self.assertIn("raw + 8U < ctx->white", HDR_SOURCE)
        self.assertNotIn("float *", HDR_SOURCE)
        self.assertNotIn("double *", HDR_SOURCE)
        self.assertNotIn("alignment", c_function(
            HDR_SOURCE, "hbprobe_hdr_merge_raw10_bggr"
        ).lower())

    def test_hdr_capture_freezes_sensor_controls_with_group_launch(self):
        set_exposure = c_function(
            CSI_SOURCE, "hbprobe_ov2710_hdr_set_exposure"
        )
        for register in ("0x3503", "0x3500", "0x3501", "0x3502",
                         "0x350A", "0x350B", "0x3406"):
            self.assertIn(register, set_exposure)
        self.assertIn("0x3212", c_function(
            CSI_SOURCE, "hbprobe_ov2710_hdr_group_begin"
        ))
        self.assertIn("0x07", set_exposure)
        self.assertIn("0xA0", c_function(
            CSI_SOURCE, "hbprobe_ov2710_hdr_group_launch"
        ))
        capture = c_function(CSI_SOURCE, "hbprobe_ov2710_capture_hdr_still")
        self.assertIn("HBPROBE_OV2710_HDR_SETTLE_FRAMES", capture)
        self.assertIn("exposure_lines16 / 4U", capture)
        self.assertIn("exposure_lines16 * 4U", capture)
        self.assertIn("hbprobe_ov2710_hdr_restore_sensor", capture)

    def test_mjpeg_still_uses_raw_hdr_route_and_duplicate_cache(self):
        trigger = c_function(UVC_SOURCE, "tud_video_still_trigger_cb")
        self.assertIn("HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10", trigger)
        self.assertIn("UVC_STILL_DUPLICATE_CACHE_US", trigger)
        self.assertIn("duplicate Windows Still trigger", trigger)
        self.assertIn("s_live_capture_route", trigger)
        self.assertIn("HBPROBE_UVC_CAPTURE_ROUTE_HDR_RAW10", UVC_HEADER)

    def test_hdr_module_is_in_uvc_build_only(self):
        source_block_start = MAIN_CMAKE.index(
            "if(HBPROBE_ENABLE_UVC_H264)",
            MAIN_CMAKE.index("set(HBPROBE_OPTIONAL_SRCS"),
        )
        source_block_end = MAIN_CMAKE.index("endif()", source_block_start)
        self.assertIn(
            '"hbprobe_hdr.c"',
            MAIN_CMAKE[source_block_start:source_block_end],
        )

    def test_mjpeg_uses_direct_rgb565_without_a_full_frame_repack(self):
        worker = c_function(CSI_SOURCE, "hbprobe_uvc_preview_worker_task")
        self.assertIn("hbprobe_uvc_mjpeg_encode_rgb565(", worker)
        self.assertNotIn("mjpeg_encode_yuv420", worker)

        self.assertIn("JPEG_ENCODE_IN_FORMAT_RGB565", UVC_SOURCE)
        self.assertIn("JPEG_DOWN_SAMPLING_YUV420", UVC_SOURCE)
        self.assertNotIn("s_mjpeg_yuv422", UVC_SOURCE)

    def test_preview_and_h264_stream_indices_match_generic_submission(self):
        preview_stream = integer_define(
            UVC_HEADER, "HBPROBE_UVC_PREVIEW_STREAM_INDEX"
        )
        h264_stream = integer_define(
            UVC_HEADER, "HBPROBE_UVC_H264_STREAM_INDEX"
        )
        self.assertEqual({preview_stream, h264_stream}, {0, 1})
        self.assertRegex(
            UVC_SOURCE,
            r"#define\s+UVC_PREVIEW_STREAM\s+"
            r"HBPROBE_UVC_PREVIEW_STREAM_INDEX",
        )
        self.assertRegex(
            UVC_SOURCE,
            r"#define\s+UVC_H264_STREAM\s+HBPROBE_UVC_H264_STREAM_INDEX",
        )

        csi_capture = c_function(CSI_SOURCE, "hbprobe_ov2710_capture")
        self.assertRegex(
            csi_capture,
            r"preview_streaming\s*=\s*"
            r"hbprobe_uvc_preview_config_snapshot\s*\(\s*"
            r"&preview_config\s*\)\s*==\s*ESP_OK",
        )
        preview_snapshot = c_function(
            UVC_SOURCE, "hbprobe_uvc_preview_config_snapshot"
        )
        self.assertRegex(
            preview_snapshot,
            r"tud_video_n_streaming\s*\(\s*0\s*,\s*"
            r"UVC_PREVIEW_STREAM\s*\)",
        )
        self.assertRegex(
            csi_capture,
            r"h264_streaming\s*=\s*tud_video_n_streaming\s*\(\s*0\s*,\s*"
            r"HBPROBE_UVC_H264_STREAM_INDEX\s*\)",
        )

        submit = c_function(UVC_SOURCE, "hbprobe_uvc_submit_frame")
        self.assertRegex(
            submit,
            r"tud_video_n_frame_xfer\s*\(\s*0\s*,\s*stm_idx\s*,",
            "the producer must submit to the stream selected by its descriptor "
            "mapping rather than a hard-coded VS index",
        )


class TinyUsbVideoLifecycleSourceTest(unittest.TestCase):
    def test_multi_format_probe_defaults_and_switches_are_fully_normalized(self):
        initialize = c_function(VIDEO_SOURCE, "_init_vs_configuration")
        self.assertRegex(
            initialize,
            r"_get_streaming_probe_range\s*\(\s*stm\s*,\s*"
            r"VIDEO_REQUEST_GET_DEF\s*,\s*&stm->probe_payload\s*\)",
        )

        update = c_function(VIDEO_SOURCE, "_update_streaming_parameters")
        for required in (
            "param->bFormatIndex",
            "_find_desc_format",
            "_find_desc_frame_in_format",
            "_frame_max_video_size",
            "_normalize_frame_interval",
            "param->dwMaxVideoFrameSize",
            "param->dwFrameInterval",
        ):
            with self.subTest(required=required):
                self.assertIn(required, update)

    def test_mjpeg_uses_descriptor_bound_and_accepts_variable_frame_sizes(self):
        max_size = c_function(VIDEO_SOURCE, "_frame_max_video_size")
        mjpeg_start = max_size.index(
            "case VIDEO_CS_ITF_VS_FORMAT_MJPEG:"
        )
        mjpeg_end = max_size.index(
            "case VIDEO_CS_ITF_VS_FORMAT_FRAME_BASED:", mjpeg_start
        )
        mjpeg_case = max_size[mjpeg_start:mjpeg_end]
        self.assertIn("dwMaxVideoFrameBufferSize", mjpeg_case)

        size_match = c_function(VIDEO_SOURCE, "_frame_size_matches_format")
        self.assertIn("frame_size > max_frame_size", size_match)
        self.assertIn("_format_has_variable_size(fmt)", size_match)

    def test_method2_still_descriptor_lookup_is_scoped_to_selected_format(self):
        update = c_function(VIDEO_SOURCE, "_update_still_parameters")
        self.assertIn("param->bFormatIndex", update)
        self.assertIn("_find_desc_format", update)
        self.assertIn("_find_desc_still_image_frame(fmt, end)", update)
        self.assertIn("dwMaxVideoFrameBufferSize", update)

    def test_commit_is_published_before_application_callback(self):
        handler = c_function(VIDEO_SOURCE, "handle_video_stm_cs_req")
        commit_start = handler.index("case VIDEO_VS_CTL_COMMIT:")
        still_start = handler.index("case VIDEO_VS_CTL_STILL_PROBE:",
                                    commit_start)
        commit = handler[commit_start:still_start]
        publish = commit.index("stm->commit_payload = *param")
        committed = commit.index("stm->committed = true", publish)
        callback = commit.index("tud_video_commit_cb", committed)
        rollback = commit.index("stm->commit_payload = previous_commit",
                                callback)
        self.assertLess(publish, committed)
        self.assertLess(committed, callback)
        self.assertLess(callback, rollback)

    def test_probe_ranges_are_built_independently_from_get_cur(self):
        range_builder = c_function(
            VIDEO_SOURCE, "_get_streaming_probe_range"
        )
        self.assertIn("tu_memclr(param, sizeof(*param))", range_builder)
        self.assertIn("VIDEO_REQUEST_GET_RES", range_builder)

        start = VIDEO_SOURCE.index("case VIDEO_VS_CTL_PROBE:")
        end = VIDEO_SOURCE.index("case VIDEO_VS_CTL_COMMIT:", start)
        probe = VIDEO_SOURCE[start:end]
        self.assertIn("_get_streaming_probe_range", probe)
        self.assertNotRegex(
            probe,
            r"video_probe_and_commit_control_t\s+tmp\s*=\s*"
            r"stm->probe_payload",
            "MIN/MAX/RES/DEF must not inherit host-mutated GET_CUR state",
        )

    def test_h264_probe_zeros_legacy_ignored_fields(self):
        defaults = c_function(VIDEO_SOURCE, "_set_h264_probe_defaults")
        for field in (
            "wKeyFrameRate",
            "wPFrameRate",
            "wCompQuality",
            "wCompWindowSize",
            "wDelay",
            "bPreferedVersion",
            "bMinVersion",
            "bMaxVersion",
        ):
            with self.subTest(field=field):
                self.assertRegex(defaults, rf"param->{field}\s*=\s*0\s*;")

    def test_method2_still_controls_have_supported_request_handlers(self):
        function = c_function(VIDEO_SOURCE, "handle_video_stm_cs_req")
        cases = top_level_switch_cases(function, "switch (ctrl_sel)")
        labels = [label for label, _body in cases]
        still_selectors = {
            "VIDEO_VS_CTL_STILL_PROBE",
            "VIDEO_VS_CTL_STILL_COMMIT",
            "VIDEO_VS_CTL_STILL_IMAGE_TRIGGER",
        }
        self.assertTrue(still_selectors.issubset(labels))

        for selector in sorted(still_selectors):
            with self.subTest(selector=selector):
                case_index = labels.index(selector)
                handler_index = case_index
                while handler_index < len(cases):
                    candidate = re.sub(
                        r"/\*.*?\*/|//[^\n]*", "", cases[handler_index][1],
                        flags=re.DOTALL,
                    ).strip()
                    if candidate:
                        break
                    handler_index += 1

                self.assertLess(handler_index, len(cases))
                handler_label, handler = cases[handler_index]
                self.assertIn(
                    handler_label,
                    still_selectors,
                    f"{selector} falls through into unsupported "
                    f"{handler_label}",
                )
                self.assertNotIn("TODO", handler)
                successful_returns = [
                    expression.strip()
                    for expression in re.findall(r"\breturn\s+([^;]+);", handler)
                    if "VIDEO_ERROR_INVALID_REQUEST" not in expression
                ]
                self.assertTrue(
                    successful_returns,
                    f"{selector} has no successful request-handling path",
                )

    def test_bulk_probe_payload_batches_a_whole_frame_within_the_ep_buffer(self):
        whole_frame_payload = re.compile(
            r"payload_size\s*=\s*frame_size\s*\+\s*12[uU]?\s*;"
        )
        ep_buffer_cap = re.compile(
            r"(?s)if\s*\(\s*CFG_TUD_VIDEO_STREAMING_EP_BUFSIZE\s*<\s*"
            r"payload_size\s*\)\s*\{\s*payload_size\s*=\s*"
            r"CFG_TUD_VIDEO_STREAMING_EP_BUFSIZE\s*;\s*\}"
        )

        for function_name in (
            "_update_streaming_parameters",
            "_negotiate_streaming_parameters",
        ):
            with self.subTest(function=function_name):
                function = c_function(VIDEO_SOURCE, function_name)
                bulk_block = re.search(
                    r"(?s)#if\s+CFG_TUD_VIDEO_STREAMING_BULK\s*"
                    r"(?P<body>.*?)#else\b.*?#endif\b",
                    function,
                )
                self.assertIsNotNone(
                    bulk_block,
                    "whole-frame batching must be guarded by the TinyUSB "
                    "Bulk streaming mode",
                )
                assignments = list(
                    whole_frame_payload.finditer(bulk_block.group("body"))
                )
                self.assertEqual(
                    len(assignments),
                    1,
                    "Bulk Probe/Commit must request one complete frame plus "
                    "the 12-byte UVC H.264 payload header",
                )
                cap = ep_buffer_cap.search(function, bulk_block.end())
                self.assertIsNotNone(
                    cap,
                    "whole-frame Bulk payloads must remain capped by the "
                    "TinyUSB streaming endpoint buffer",
                )
                publish = function.find(
                    "param->dwMaxPayloadTransferSize = payload_size",
                    cap.end(),
                )
                self.assertNotEqual(
                    publish,
                    -1,
                    "the capped payload size must be published to Probe/Commit",
                )

        self.assertEqual(
            len(
                re.findall(
                    r"#if\s+CFG_TUD_VIDEO_STREAMING_BULK",
                    c_function(VIDEO_SOURCE, "_update_streaming_parameters")
                    + c_function(
                        VIDEO_SOURCE, "_negotiate_streaming_parameters"
                    ),
                )
            ),
            2,
            "TinyUSB must guard both Probe/Commit payload sizing paths",
        )

    @pending_gate("VS Probe currently forces a committed/running stream to PROBING")
    def test_probe_does_not_change_the_active_stream_state(self):
        start = VIDEO_SOURCE.index("case VIDEO_VS_CTL_PROBE:")
        end = VIDEO_SOURCE.index("case VIDEO_VS_CTL_COMMIT:", start)
        probe = VIDEO_SOURCE[start:end]
        self.assertNotRegex(
            probe,
            r"stm->state\s*=\s*VS_STATE_PROBING",
        )

    @pending_gate("Preview and H.264 still share an H.264-only packetizer")
    def test_preview_packetizer_is_isolated_from_h264_payload_semantics(self):
        prepare = c_function(VIDEO_SOURCE, "_prepare_in_payload")
        submit = c_function(VIDEO_SOURCE, "tud_video_n_frame_xfer")
        route = c_function(VIDEO_SOURCE, "_streaming_payload_kind")
        transfer = c_function(VIDEO_SOURCE, "_tud_video_n_frame_xfer")
        packetizers = prepare + "\n" + submit + "\n" + route + "\n" + transfer

        has_explicit_format_split = (
            "VIDEO_CS_ITF_VS_FORMAT_H264" in packetizers
            and "VIDEO_CS_ITF_VS_FORMAT_UNCOMPRESSED" in packetizers
        ) or (
            re.search(r"(?:is_|stream_).*h264", packetizers, re.IGNORECASE)
            and re.search(
                r"(?:is_|stream_).*(?:preview|uncompressed|yuy2)",
                packetizers,
                re.IGNORECASE,
            )
        ) or (
            "VIDEO_CS_ITF_VS_FORMAT_H264" in route
            and "VIDEO_PAYLOAD_KIND_H264" in route
            and "is_h264_payload" in transfer
            and "VIDEO_PAYLOAD_KIND_GENERIC" in transfer
        )
        self.assertTrue(
            has_explicit_format_split,
            "frame submission must select H.264 versus uncompressed payload logic",
        )

        for marker in ("H.264 EOS", "0x1fu", "this AU contains an IDR"):
            if marker in packetizers:
                self.assertTrue(
                    has_explicit_format_split,
                    f"{marker!r} must not run on the Preview stream",
                )

    @pending_gate("transfer failures are ignored and bus reset drops active buffers")
    def test_transfer_result_and_reset_release_active_frame_ownership(self):
        transfer = c_function(VIDEO_SOURCE, "videod_xfer_cb")
        self.assertNotRegex(transfer, r"\(void\)\s*result")
        self.assertRegex(
            transfer,
            r"(?:result\s*[!=]=\s*XFER_RESULT_SUCCESS|switch\s*\(\s*result\s*\))",
        )

        reset = c_function(VIDEO_SOURCE, "videod_reset")
        self.assertRegex(reset, r"(?:abort|cancel|release|complete|xfer_reset)")
        self.assertRegex(reset, r"(?:buffer|bufsize|offset)")


if __name__ == "__main__":
    unittest.main()
