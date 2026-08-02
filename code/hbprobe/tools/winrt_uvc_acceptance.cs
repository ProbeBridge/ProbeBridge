using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text;
using System.Threading.Tasks;
using Windows.Devices.Enumeration;
using Windows.Foundation;
using Windows.Graphics.Imaging;
using Windows.Media.Capture;
using Windows.Media.Capture.Frames;
using Windows.Media.MediaProperties;
using Windows.Storage;
using Windows.Storage.FileProperties;
using Windows.Storage.Streams;

internal static class WinrtUvcAcceptance
{
    private const int ExitUsage = 1;
    private const int ExitRequirements = 2;
    private const int ExitCapture = 3;
    private const int ProfileRequestDefaultFramesPerSecond = 25;
    private const uint ProfileRequestBitrate = 4000000;

    private sealed class Options
    {
        public string DeviceNeedle = "HBProbe";
        public bool Help;
        public bool ListDevices;
        public bool Require1080p;
        public string PhotoPath;
        public string RecordPath;
        public bool RecordProfileRequest;
        public bool RecordColorSource;
        public int PhotoCount = 1;
        public int Width = 1920;
        public int Height = 1080;
        public int FramesPerSecond;
        public int Seconds = 5;
        public int OperationTimeoutMs = 10000;
        public PhotoCaptureSource PhotoSource = PhotoCaptureSource.Auto;
    }

    private sealed class FormatInfo
    {
        public MediaStreamType Stream;
        public int Index;
        public IMediaEncodingProperties Properties;
        public string RuntimeType = "unknown";
        public string Type = "";
        public string Subtype = "";
        public uint Width;
        public uint Height;
        public uint FrameRateNumerator;
        public uint FrameRateDenominator;
        public uint Bitrate;
        public int ProfileId = -1;

        public double FramesPerSecond
        {
            get
            {
                return FrameRateDenominator == 0 ? 0.0 :
                    (double)FrameRateNumerator / FrameRateDenominator;
            }
        }
    }

    private sealed class PhotoResult
    {
        public string Path = "";
        public ulong Bytes;
        public uint Width;
        public uint Height;
        public double ElapsedMs;
    }

    private sealed class RecordResult
    {
        public string Path = "";
        public ulong Bytes;
        public uint Width;
        public uint Height;
        public uint Bitrate;
        public double DurationSeconds;
        public double ElapsedMs;
    }

    [STAThread]
    private static int Main(string[] args)
    {
        try
        {
            Options options = ParseOptions(args);
            if (options.Help)
            {
                PrintUsage();
                return 0;
            }
            return RunAsync(options).GetAwaiter().GetResult();
        }
        catch (ArgumentException exception)
        {
            PrintError("arguments", exception);
            PrintUsage();
            return ExitUsage;
        }
        catch (Exception exception)
        {
            PrintError("unhandled", exception);
            return ExitCapture;
        }
    }

    private static async Task<int> RunAsync(Options options)
    {
        /* Microsoft requires the first MediaCapture.InitializeAsync call to
         * originate on the application's STA thread.  A console application
         * has no SynchronizationContext, so awaiting device enumeration here
         * would resume RunAsync on a pool MTA.  Complete enumeration before
         * the first await and keep InitializeAsync's invocation on Main's STA. */
        DeviceInformationCollection devices = WithTimeout(
            ToTask(DeviceInformation.FindAllAsync(DeviceClass.VideoCapture)),
            options.OperationTimeoutMs, "enumerate devices").
            GetAwaiter().GetResult();

        DeviceInformation selected = null;
        foreach (DeviceInformation device in devices)
        {
            bool matches = device.Name.IndexOf(options.DeviceNeedle,
                StringComparison.OrdinalIgnoreCase) >= 0;
            PrintDevice(device, matches);
            if (selected == null && matches) selected = device;
        }

        if (options.ListDevices) return 0;
        if (selected == null)
            throw new InvalidOperationException("Camera not found: " +
                                                options.DeviceNeedle);

        PrintVideoProfiles(selected.Id);

        IReadOnlyList<MediaFrameSourceGroup> sourceGroups = WithTimeout(
            ToTask(MediaFrameSourceGroup.FindAllAsync()),
            options.OperationTimeoutMs, "enumerate media frame source groups").
            GetAwaiter().GetResult();
        MediaFrameSourceGroup selectedSourceGroup = null;
        foreach (MediaFrameSourceGroup group in sourceGroups)
        {
            bool matches = group.DisplayName.IndexOf(options.DeviceNeedle,
                StringComparison.OrdinalIgnoreCase) >= 0;
            foreach (MediaFrameSourceInfo info in group.SourceInfos)
            {
                DeviceInformation sourceDevice = info.DeviceInformation;
                if (sourceDevice != null &&
                    (sourceDevice.Id.Equals(selected.Id,
                         StringComparison.OrdinalIgnoreCase) ||
                     sourceDevice.Name.IndexOf(options.DeviceNeedle,
                         StringComparison.OrdinalIgnoreCase) >= 0))
                {
                    matches = true;
                }
            }
            Console.WriteLine(
                "{\"event\":\"frame_source_group\",\"display_name\":" +
                JsonString(group.DisplayName) + ",\"id\":" +
                JsonString(group.Id) + ",\"source_count\":" +
                group.SourceInfos.Count + ",\"matches\":" + Bool(matches) +
                "}");
            if (selectedSourceGroup == null && matches)
                selectedSourceGroup = group;
        }

        bool photoReady = false;
        bool recordReady = false;
        bool colorRecordReady = false;
        bool captureRequested = options.PhotoPath != null ||
                                options.RecordPath != null;

        using (MediaCapture capture = new MediaCapture())
        {
            MediaCaptureInitializationSettings settings =
                new MediaCaptureInitializationSettings();
            if (selectedSourceGroup != null)
                settings.SourceGroup = selectedSourceGroup;
            else
                settings.VideoDeviceId = selected.Id;
            settings.StreamingCaptureMode = StreamingCaptureMode.Video;
            settings.PhotoCaptureSource = options.PhotoSource;

            Stopwatch initializeWatch = Stopwatch.StartNew();
            await WithTimeout(ToTask(capture.InitializeAsync(settings)),
                              options.OperationTimeoutMs,
                              "MediaCapture.InitializeAsync");
            initializeWatch.Stop();
            MediaCaptureSettings activeSettings = capture.MediaCaptureSettings;
            Console.WriteLine(
                "{\"event\":\"initialized\",\"device\":" +
                JsonString(selected.Name) + ",\"photo_source\":" +
                JsonString(options.PhotoSource.ToString()) +
                ",\"video_device_characteristic\":" +
                JsonString(activeSettings.VideoDeviceCharacteristic.ToString()) +
                ",\"concurrent_record_photo\":" +
                Bool(activeSettings.ConcurrentRecordAndPhotoSupported) +
                ",\"concurrent_record_photo_sequence\":" +
                Bool(activeSettings.ConcurrentRecordAndPhotoSequenceSupported) +
                ",\"elapsed_ms\":" +
                Number(initializeWatch.Elapsed.TotalMilliseconds) + "}");

            Dictionary<MediaStreamType, List<FormatInfo>> streams =
                new Dictionary<MediaStreamType, List<FormatInfo>>();
            MediaStreamType[] streamTypes = new MediaStreamType[]
            {
                MediaStreamType.VideoPreview,
                MediaStreamType.VideoRecord,
                MediaStreamType.Photo
            };

            foreach (MediaStreamType streamType in streamTypes)
            {
                List<FormatInfo> formats = EnumerateFormats(
                    capture, streamType);
                streams[streamType] = formats;
                foreach (FormatInfo format in formats) PrintFormat(format);
                PrintCurrentFormat(capture, streamType);
            }

            FormatInfo photoFormat = SelectPhotoFormat(
                streams[MediaStreamType.Photo], options.Width,
                options.Height);
            FormatInfo recordFormat = SelectRecordFormat(
                streams[MediaStreamType.VideoRecord], options.Width,
                options.Height, options.FramesPerSecond);
            FormatInfo colorRecordFormat = SelectColorRecordFormat(
                streams[MediaStreamType.VideoRecord], options.Width,
                options.Height, options.FramesPerSecond);
            photoReady = photoFormat != null;
            recordReady = recordFormat != null;
            colorRecordReady = colorRecordFormat != null;

            Console.WriteLine(
                "{\"event\":\"capability\",\"target_width\":" +
                options.Width + ",\"target_height\":" + options.Height +
                ",\"target_fps\":" + options.FramesPerSecond +
                ",\"photo_ready\":" + Bool(photoReady) +
                ",\"record_h264_ready\":" + Bool(recordReady) +
                ",\"record_color_ready\":" + Bool(colorRecordReady) +
                ",\"record_mode\":" + JsonString(
                    RecordMode(options)) + "}");

            MediaFrameReader photoPreviewReader = null;
            try
            {
                if (options.PhotoPath != null)
                {
                    if (photoFormat == null)
                        throw new InvalidOperationException(
                            "No exact " + options.Width + "x" + options.Height +
                            " native Photo media property is available");
                    await WithTimeout(ToTask(capture.VideoDeviceController.
                            SetMediaStreamPropertiesAsync(
                                MediaStreamType.Photo,
                                photoFormat.Properties)),
                        options.OperationTimeoutMs,
                        "select Photo media property before preview");
                }

                if (options.PhotoPath != null &&
                    options.PhotoSource != PhotoCaptureSource.VideoPreview)
                {
                    photoPreviewReader = await StartPhotoPreviewReaderAsync(
                        capture, options.OperationTimeoutMs);
                    Console.WriteLine(
                        "{\"event\":\"photo_preview\",\"mode\":\"frame_reader\"," +
                        "\"status\":\"started\"}");
                }

                if (options.PhotoPath != null)
                {
                    for (int photoIndex = 0;
                         photoIndex < options.PhotoCount; ++photoIndex)
                    {
                        string photoPath = options.PhotoCount == 1
                            ? options.PhotoPath
                            : BuildSequencePath(options.PhotoPath,
                                                photoIndex + 1);
                        PhotoResult result = await CapturePhotoAsync(
                            capture, photoPath,
                            options.OperationTimeoutMs);
                        PrintPhoto(result);
                        if (result.Width != (uint)options.Width ||
                            result.Height != (uint)options.Height)
                            throw new InvalidDataException(
                                "Captured JPEG is not the requested native resolution");
                    }
                }
            }
            catch
            {
                if (photoPreviewReader != null) photoPreviewReader.Dispose();
                throw;
            }

            if (photoPreviewReader != null)
            {
                await WithTimeout(ToTask(photoPreviewReader.StopAsync()),
                                  options.OperationTimeoutMs,
                                  "stop frame-reader preview after photo");
                photoPreviewReader.Dispose();
                Console.WriteLine(
                    "{\"event\":\"photo_preview\",\"mode\":\"frame_reader\"," +
                    "\"status\":\"stopped\"}");
            }

            if (options.RecordPath != null)
            {
                RecordResult result;
                if (options.RecordColorSource)
                {
                    if (colorRecordFormat == null)
                        throw new InvalidOperationException(
                            "No exact non-H.264 Color source " +
                            options.Width + "x" + options.Height +
                            FormatFpsRequirement(options.FramesPerSecond) +
                            " is available for Camera-style recording");
                    int requestFps = options.FramesPerSecond > 0
                        ? options.FramesPerSecond
                        : (int)Math.Round(colorRecordFormat.FramesPerSecond);
                    if (requestFps <= 0)
                        requestFps = ProfileRequestDefaultFramesPerSecond;
                    PrintColorRecordRequest(options, colorRecordFormat,
                                            requestFps);
                    result = await CaptureColorRecordAsync(
                        capture, colorRecordFormat, options.RecordPath,
                        options.Width, options.Height, requestFps,
                        ProfileRequestBitrate, options.Seconds,
                        options.OperationTimeoutMs);
                    PrintColorRecord(result, colorRecordFormat, requestFps,
                                     ProfileRequestBitrate);
                }
                else if (options.RecordProfileRequest)
                {
                    int requestFps = options.FramesPerSecond > 0
                        ? options.FramesPerSecond
                        : ProfileRequestDefaultFramesPerSecond;
                    PrintProfileRecordRequest(options, requestFps);
                    result = await CaptureProfileRequestedRecordAsync(
                        capture, options.RecordPath, options.Width,
                        options.Height, requestFps, ProfileRequestBitrate,
                        options.Seconds, options.OperationTimeoutMs);
                    PrintProfileRequestedRecord(result, options.Width,
                                                options.Height, requestFps,
                                                ProfileRequestBitrate);
                }
                else
                {
                    if (recordFormat == null)
                        throw new InvalidOperationException(
                            "No exact H.264 " + options.Width + "x" +
                            options.Height + FormatFpsRequirement(
                                options.FramesPerSecond) +
                            " native VideoRecord media property is available");
                    result = await CaptureRecordAsync(
                        capture, recordFormat, options.RecordPath,
                        options.Seconds, options.OperationTimeoutMs);
                    PrintRecord(result, recordFormat);
                }
                if (result.Width != 0 &&
                    (result.Width != (uint)options.Width ||
                     result.Height != (uint)options.Height))
                    throw new InvalidDataException(
                        "Recorded MP4 metadata is not the requested resolution");
            }
        }

        bool requirementsMet = photoReady &&
            (options.RecordColorSource ? colorRecordReady : recordReady);
        string status = requirementsMet ? "ok" : "not_ready";
        Console.WriteLine(
            "{\"event\":\"summary\",\"status\":" + JsonString(status) +
            ",\"target_width\":" + options.Width +
            ",\"target_height\":" + options.Height +
            ",\"photo_target\":" + Bool(photoReady) +
            ",\"record_h264_target\":" + Bool(recordReady) +
            ",\"capture_requested\":" + Bool(captureRequested) +
            ",\"record_mode\":" + JsonString(
                RecordMode(options)) +
            ",\"profile_request\":" +
                Bool(options.RecordProfileRequest) +
            ",\"color_source_record\":" +
                Bool(options.RecordColorSource) + "}");

        if (options.Require1080p && !requirementsMet)
            return ExitRequirements;
        return 0;
    }

    private static List<FormatInfo> EnumerateFormats(
        MediaCapture capture, MediaStreamType streamType)
    {
        List<FormatInfo> formats = new List<FormatInfo>();
        IReadOnlyList<IMediaEncodingProperties> properties;
        try
        {
            properties = capture.VideoDeviceController.
                GetAvailableMediaStreamProperties(streamType);
        }
        catch (Exception exception)
        {
            Console.WriteLine(
                "{\"event\":\"stream_error\",\"stream\":" +
                JsonString(streamType.ToString()) + ",\"hresult\":" +
                JsonString(HexHResult(exception.HResult)) +
                ",\"message\":" + JsonString(exception.Message) + "}");
            return formats;
        }

        for (int index = 0; index < properties.Count; ++index)
        {
            FormatInfo format = DescribeFormat(streamType, index,
                                               properties[index]);
            formats.Add(format);
        }
        return formats;
    }

    private static void PrintVideoProfiles(string videoDeviceId)
    {
        bool profileSupported;
        try
        {
            profileSupported = MediaCapture.IsVideoProfileSupported(
                videoDeviceId);
        }
        catch (Exception exception)
        {
            Console.WriteLine(
                "{\"event\":\"video_profile_error\",\"stage\":" +
                JsonString("IsVideoProfileSupported") + ",\"hresult\":" +
                JsonString(HexHResult(exception.HResult)) +
                ",\"message\":" + JsonString(exception.Message) + "}");
            profileSupported = false;
        }

        IReadOnlyList<MediaCaptureVideoProfile> profiles;
        try
        {
            profiles = MediaCapture.FindAllVideoProfiles(videoDeviceId);
        }
        catch (Exception exception)
        {
            Console.WriteLine(
                "{\"event\":\"video_profile_error\",\"stage\":" +
                JsonString("FindAllVideoProfiles") + ",\"hresult\":" +
                JsonString(HexHResult(exception.HResult)) +
                ",\"message\":" + JsonString(exception.Message) + "}");
            return;
        }

        Console.WriteLine(
            "{\"event\":\"video_profiles\",\"supported\":" +
            Bool(profileSupported) + ",\"count\":" + profiles.Count + "}");
        for (int profileIndex = 0;
             profileIndex < profiles.Count; ++profileIndex)
        {
            MediaCaptureVideoProfile profile = profiles[profileIndex];
            Console.WriteLine(
                "{\"event\":\"video_profile\",\"index\":" +
                profileIndex + ",\"id\":" + JsonString(profile.Id) +
                ",\"video_device_id\":" +
                JsonString(profile.VideoDeviceId) +
                ",\"preview_description_count\":" +
                profile.SupportedPreviewMediaDescription.Count +
                ",\"record_description_count\":" +
                profile.SupportedRecordMediaDescription.Count +
                ",\"photo_description_count\":" +
                profile.SupportedPhotoMediaDescription.Count + "}");
            PrintVideoProfileMediaDescriptions(
                profileIndex, profile.Id,
                "SupportedPreviewMediaDescription",
                profile.SupportedPreviewMediaDescription);
            PrintVideoProfileMediaDescriptions(
                profileIndex, profile.Id,
                "SupportedRecordMediaDescription",
                profile.SupportedRecordMediaDescription);
            PrintVideoProfileMediaDescriptions(
                profileIndex, profile.Id,
                "SupportedPhotoMediaDescription",
                profile.SupportedPhotoMediaDescription);
        }
    }

    private static void PrintVideoProfileMediaDescriptions(
        int profileIndex, string profileId, string listName,
        IReadOnlyList<MediaCaptureVideoProfileMediaDescription> descriptions)
    {
        for (int index = 0; index < descriptions.Count; ++index)
        {
            MediaCaptureVideoProfileMediaDescription description =
                descriptions[index];
            string summary = description.Width + "x" + description.Height +
                "@" + Number(description.FrameRate) + " " +
                (description.Subtype ?? "");
            Console.WriteLine(
                "{\"event\":\"video_profile_media_description\"" +
                ",\"profile_index\":" + profileIndex +
                ",\"profile_id\":" + JsonString(profileId) +
                ",\"list\":" + JsonString(listName) +
                ",\"index\":" + index +
                ",\"description\":" + JsonString(summary) +
                ",\"subtype\":" + JsonString(description.Subtype) +
                ",\"width\":" + description.Width +
                ",\"height\":" + description.Height +
                ",\"fps\":" + Number(description.FrameRate) + "}");
        }
    }

    private static FormatInfo DescribeFormat(
        MediaStreamType stream, int index,
        IMediaEncodingProperties properties)
    {
        FormatInfo format = new FormatInfo();
        format.Stream = stream;
        format.Index = index;
        format.Properties = properties;
        format.Type = properties.Type ?? "";
        format.Subtype = properties.Subtype ?? "";

        VideoEncodingProperties video = properties as VideoEncodingProperties;
        if (video != null)
        {
            format.RuntimeType = "video";
            format.Width = video.Width;
            format.Height = video.Height;
            if (video.FrameRate != null)
            {
                format.FrameRateNumerator = video.FrameRate.Numerator;
                format.FrameRateDenominator = video.FrameRate.Denominator;
            }
            format.Bitrate = video.Bitrate;
            format.ProfileId = video.ProfileId;
            return format;
        }

        ImageEncodingProperties image = properties as ImageEncodingProperties;
        if (image != null)
        {
            format.RuntimeType = "image";
            format.Width = image.Width;
            format.Height = image.Height;
        }
        return format;
    }

    private static void PrintCurrentFormat(MediaCapture capture,
                                           MediaStreamType streamType)
    {
        try
        {
            IMediaEncodingProperties properties = capture.VideoDeviceController.
                GetMediaStreamProperties(streamType);
            FormatInfo format = DescribeFormat(streamType, -1, properties);
            Console.WriteLine(FormatJson("current_format", format));
        }
        catch (Exception exception)
        {
            Console.WriteLine(
                "{\"event\":\"current_format_error\",\"stream\":" +
                JsonString(streamType.ToString()) + ",\"hresult\":" +
                JsonString(HexHResult(exception.HResult)) +
                ",\"message\":" + JsonString(exception.Message) + "}");
        }
    }

    private static FormatInfo SelectPhotoFormat(
        List<FormatInfo> formats, int width, int height)
    {
        FormatInfo selected = null;
        foreach (FormatInfo format in formats)
        {
            if (format.Width != (uint)width || format.Height != (uint)height)
                continue;
            if (selected == null || PhotoScore(format) > PhotoScore(selected))
                selected = format;
        }
        return selected;
    }

    private static int PhotoScore(FormatInfo format)
    {
        string subtype = format.Subtype.ToUpperInvariant();
        if (subtype == "JPEG" || subtype == "MJPG") return 3;
        if (format.RuntimeType == "image") return 2;
        return 1;
    }

    private static FormatInfo SelectRecordFormat(
        List<FormatInfo> formats, int width, int height, int fps)
    {
        FormatInfo selected = null;
        foreach (FormatInfo format in formats)
        {
            if (format.Width != (uint)width || format.Height != (uint)height)
                continue;
            if (!IsH264(format.Subtype)) continue;
            if (fps > 0 && !RateMatches(format, fps)) continue;
            if (selected == null ||
                format.FramesPerSecond > selected.FramesPerSecond)
                selected = format;
        }
        return selected;
    }

    private static FormatInfo SelectColorRecordFormat(
        List<FormatInfo> formats, int width, int height, int fps)
    {
        FormatInfo selected = null;
        foreach (FormatInfo format in formats)
        {
            if (format.Width != (uint)width || format.Height != (uint)height)
                continue;
            if (IsH264(format.Subtype)) continue;
            if (fps > 0 && !RateMatches(format, fps)) continue;
            if (selected == null ||
                ColorSourceRank(format.Subtype) >
                    ColorSourceRank(selected.Subtype) ||
                (ColorSourceRank(format.Subtype) ==
                     ColorSourceRank(selected.Subtype) &&
                 format.FramesPerSecond > selected.FramesPerSecond))
                selected = format;
        }
        return selected;
    }

    private static int ColorSourceRank(string subtype)
    {
        if (subtype == null) return 0;
        if (subtype.Equals("MJPG", StringComparison.OrdinalIgnoreCase) ||
            subtype.Equals("MJPEG", StringComparison.OrdinalIgnoreCase) ||
            subtype.Equals("JPEG", StringComparison.OrdinalIgnoreCase))
            return 3;
        if (subtype.Equals("NV12", StringComparison.OrdinalIgnoreCase) ||
            subtype.Equals("YUY2", StringComparison.OrdinalIgnoreCase))
            return 2;
        return 1;
    }

    private static bool IsH264(string subtype)
    {
        if (subtype == null) return false;
        return subtype.Equals("H264", StringComparison.OrdinalIgnoreCase) ||
               subtype.IndexOf("34363248", StringComparison.OrdinalIgnoreCase) >= 0;
    }

    private static bool RateMatches(FormatInfo format, int fps)
    {
        if (format.FrameRateDenominator == 0) return false;
        return Math.Abs(format.FramesPerSecond - fps) < 0.05;
    }

    private static async Task<PhotoResult> CapturePhotoAsync(
        MediaCapture capture, string outputPath, int timeoutMs)
    {
        StorageFile file = await CreateOutputFileAsync(outputPath, timeoutMs);
        Stopwatch watch = Stopwatch.StartNew();
        await WithTimeout(ToTask(capture.CapturePhotoToStorageFileAsync(
                ImageEncodingProperties.CreateJpeg(), file)),
            timeoutMs, "capture photo");
        watch.Stop();

        BasicProperties basic = await WithTimeout(
            ToTask(file.GetBasicPropertiesAsync()), timeoutMs,
            "read photo file properties");
        IRandomAccessStreamWithContentType stream = await WithTimeout(
            ToTask(file.OpenReadAsync()), timeoutMs, "open captured photo");
        BitmapDecoder decoder = null;
        try
        {
            decoder = await WithTimeout(ToTask(BitmapDecoder.CreateAsync(stream)),
                                        timeoutMs, "decode captured photo header");
            PhotoResult result = new PhotoResult();
            result.Path = Path.GetFullPath(outputPath);
            result.Bytes = basic.Size;
            result.Width = decoder.PixelWidth;
            result.Height = decoder.PixelHeight;
            result.ElapsedMs = watch.Elapsed.TotalMilliseconds;
            return result;
        }
        finally
        {
            stream.Dispose();
        }
    }

    private static async Task<RecordResult> CaptureRecordAsync(
        MediaCapture capture, FormatInfo format, string outputPath,
        int seconds, int timeoutMs)
    {
        VideoEncodingProperties video =
            format.Properties as VideoEncodingProperties;
        if (video == null)
            throw new InvalidOperationException(
                "Selected H.264 VideoRecord property is not a video property");

        await WithTimeout(ToTask(capture.VideoDeviceController.
            SetMediaStreamPropertiesAsync(MediaStreamType.VideoRecord,
                                          format.Properties)),
            timeoutMs, "select VideoRecord media property");

        MediaEncodingProfile profile =
            MediaEncodingProfile.CreateMp4(VideoEncodingQuality.Auto);
        profile.Audio = null;
        profile.Video = video;

        return await CaptureRecordWithProfileAsync(
            capture, profile, outputPath, seconds, timeoutMs,
            "enumerated_native", true);
    }

    private static async Task<RecordResult> CaptureProfileRequestedRecordAsync(
        MediaCapture capture, string outputPath, int width, int height,
        int framesPerSecond, uint bitrate, int seconds, int timeoutMs)
    {
        MediaEncodingProfile profile =
            MediaEncodingProfile.CreateMp4(VideoEncodingQuality.HD1080p);
        profile.Audio = null;
        profile.Video.Width = checked((uint)width);
        profile.Video.Height = checked((uint)height);
        profile.Video.FrameRate.Numerator = checked((uint)framesPerSecond);
        profile.Video.FrameRate.Denominator = 1;
        profile.Video.Bitrate = bitrate;
        profile.Video.ProfileId = 66; // H.264 Baseline / Constrained Baseline.
        profile.Video.PixelAspectRatio.Numerator = 1;
        profile.Video.PixelAspectRatio.Denominator = 1;

        // This diagnostic intentionally does not call
        // VideoDeviceController.SetMediaStreamPropertiesAsync. It tests
        // whether MediaCapture can negotiate the explicitly requested H.264
        // output profile even when the controller does not enumerate it.
        return await CaptureRecordWithProfileAsync(
            capture, profile, outputPath, seconds, timeoutMs,
            "profile_request", false);
    }

    private static async Task<RecordResult> CaptureColorRecordAsync(
        MediaCapture capture, FormatInfo source, string outputPath,
        int width, int height, int framesPerSecond, uint bitrate,
        int seconds, int timeoutMs)
    {
        VideoEncodingProperties sourceVideo =
            source.Properties as VideoEncodingProperties;
        if (sourceVideo == null || IsH264(source.Subtype))
            throw new InvalidOperationException(
                "Selected Camera-style source is not a non-H.264 video type");

        await WithTimeout(ToTask(capture.VideoDeviceController.
            SetMediaStreamPropertiesAsync(MediaStreamType.VideoRecord,
                                          source.Properties)),
            timeoutMs, "select 1080p Color VideoRecord media property");

        MediaEncodingProfile profile =
            MediaEncodingProfile.CreateMp4(VideoEncodingQuality.HD1080p);
        profile.Audio = null;
        profile.Video.Width = checked((uint)width);
        profile.Video.Height = checked((uint)height);
        profile.Video.FrameRate.Numerator = checked((uint)framesPerSecond);
        profile.Video.FrameRate.Denominator = 1;
        profile.Video.Bitrate = bitrate;
        profile.Video.ProfileId = 66;
        profile.Video.PixelAspectRatio.Numerator = 1;
        profile.Video.PixelAspectRatio.Denominator = 1;

        return await CaptureRecordWithProfileAsync(
            capture, profile, outputPath, seconds, timeoutMs,
            "camera_color_source", false);
    }

    private static async Task<RecordResult> CaptureRecordWithProfileAsync(
        MediaCapture capture, MediaEncodingProfile profile, string outputPath,
        int seconds, int timeoutMs, string routeMode,
        bool sinkProfileUsesEnumeratedNativeType)
    {
        StorageFile file = await CreateOutputFileAsync(outputPath, timeoutMs);
        LowLagMediaRecording recording = null;
        bool started = false;
        Exception recordFailure = null;
        string operationStage = "prepare";
        Stopwatch watch = Stopwatch.StartNew();
        PrintRecordRoute(capture, profile.Video, routeMode,
                         sinkProfileUsesEnumeratedNativeType,
                         "before_prepare");
        try
        {
            recording = await WithTimeout(ToTask(
                capture.PrepareLowLagRecordToStorageFileAsync(profile, file)),
                timeoutMs, "prepare MP4 recording");
            PrintRecordRoute(capture, profile.Video, routeMode,
                             sinkProfileUsesEnumeratedNativeType,
                             "after_prepare");
            operationStage = "start";
            await WithTimeout(ToTask(recording.StartAsync()), timeoutMs,
                              "start MP4 recording");
            started = true;
            PrintRecordRoute(capture, profile.Video, routeMode,
                             sinkProfileUsesEnumeratedNativeType,
                             "after_start");
            await Task.Delay(checked(seconds * 1000));
            operationStage = "stop";
            await WithTimeout(ToTask(recording.StopAsync()), timeoutMs,
                              "stop MP4 recording");
            started = false;
            operationStage = "finish";
            await WithTimeout(ToTask(recording.FinishAsync()), timeoutMs,
                              "finish MP4 recording");
            recording = null;
        }
        catch (Exception exception)
        {
            recordFailure = exception;
            PrintRecordRoute(capture, profile.Video, routeMode,
                             sinkProfileUsesEnumeratedNativeType,
                             "after_" + operationStage + "_failure");
        }
        if (recording != null)
        {
            if (started)
            {
                try
                {
                    await WithTimeout(ToTask(recording.StopAsync()),
                                      timeoutMs, "cleanup recording stop");
                }
                catch { }
            }
            try
            {
                await WithTimeout(ToTask(recording.FinishAsync()),
                                  timeoutMs, "cleanup recording finish");
            }
            catch { }
        }
        if (recordFailure != null) throw recordFailure;
        watch.Stop();

        BasicProperties basic = await WithTimeout(
            ToTask(file.GetBasicPropertiesAsync()), timeoutMs,
            "read record file properties");
        VideoProperties properties = null;
        try
        {
            properties = await WithTimeout(
                ToTask(file.Properties.GetVideoPropertiesAsync()), timeoutMs,
                "read MP4 video properties");
        }
        catch (Exception exception)
        {
            Console.Error.WriteLine(
                "warning: MP4 property handler failed: {0} ({1})",
                exception.Message, HexHResult(exception.HResult));
        }

        RecordResult result = new RecordResult();
        result.Path = Path.GetFullPath(outputPath);
        result.Bytes = basic.Size;
        result.ElapsedMs = watch.Elapsed.TotalMilliseconds;
        if (properties != null)
        {
            result.Width = properties.Width;
            result.Height = properties.Height;
            result.Bitrate = properties.Bitrate;
            result.DurationSeconds = properties.Duration.TotalSeconds;
        }
        return result;
    }

    private static void PrintRecordRoute(
        MediaCapture capture, VideoEncodingProperties sinkVideo,
        string routeMode, bool sinkProfileUsesEnumeratedNativeType,
        string stage)
    {
        try
        {
            IMediaEncodingProperties rawCurrent =
                capture.VideoDeviceController.GetMediaStreamProperties(
                    MediaStreamType.VideoRecord);
            VideoEncodingProperties current =
                rawCurrent as VideoEncodingProperties;
            if (current == null)
            {
                Console.WriteLine(
                    "{\"event\":\"record_route\",\"mode\":" +
                    JsonString(routeMode) + ",\"stage\":" +
                    JsonString(stage) +
                    ",\"assessment\":\"non_video_record_property\"" +
                    ",\"current_subtype\":" +
                    JsonString(rawCurrent.Subtype) + "}");
                return;
            }

            bool currentIsH264 = IsH264(current.Subtype);
            bool visibleFieldsIdentical = VideoFieldsEqual(current, sinkVideo);
            bool passthroughProven =
                sinkProfileUsesEnumeratedNativeType && currentIsH264 &&
                visibleFieldsIdentical;
            string assessment;
            if (passthroughProven)
                assessment = "native_h264_passthrough_proven";
            else if (!currentIsH264)
                assessment = "non_h264_source_host_transform_required";
            else if (!sinkProfileUsesEnumeratedNativeType)
                assessment = "h264_selected_exact_media_type_not_proven";
            else
                assessment = "native_h264_visible_type_mismatch";

            Console.WriteLine(
                "{\"event\":\"record_route\",\"mode\":" +
                JsonString(routeMode) + ",\"stage\":" +
                JsonString(stage) + ",\"assessment\":" +
                JsonString(assessment) +
                ",\"native_h264_source_selected\":" +
                Bool(currentIsH264) +
                ",\"native_h264_passthrough_proven\":" +
                Bool(passthroughProven) +
                ",\"sink_profile_uses_enumerated_native_type\":" +
                Bool(sinkProfileUsesEnumeratedNativeType) +
                ",\"visible_media_fields_identical\":" +
                Bool(visibleFieldsIdentical) +
                ",\"current_subtype\":" + JsonString(current.Subtype) +
                ",\"current_width\":" + current.Width +
                ",\"current_height\":" + current.Height +
                ",\"current_fps_numerator\":" +
                current.FrameRate.Numerator +
                ",\"current_fps_denominator\":" +
                current.FrameRate.Denominator +
                ",\"current_bitrate\":" + current.Bitrate +
                ",\"current_profile_id\":" + current.ProfileId +
                ",\"sink_subtype\":" + JsonString(sinkVideo.Subtype) +
                ",\"sink_width\":" + sinkVideo.Width +
                ",\"sink_height\":" + sinkVideo.Height +
                ",\"sink_fps_numerator\":" +
                sinkVideo.FrameRate.Numerator +
                ",\"sink_fps_denominator\":" +
                sinkVideo.FrameRate.Denominator +
                ",\"sink_bitrate\":" + sinkVideo.Bitrate +
                ",\"sink_profile_id\":" + sinkVideo.ProfileId + "}");
        }
        catch (Exception exception)
        {
            Console.WriteLine(
                "{\"event\":\"record_route_error\",\"mode\":" +
                JsonString(routeMode) + ",\"stage\":" +
                JsonString(stage) + ",\"hresult\":" +
                JsonString(HexHResult(exception.HResult)) +
                ",\"message\":" + JsonString(exception.Message) + "}");
        }
    }

    private static bool VideoFieldsEqual(VideoEncodingProperties left,
                                         VideoEncodingProperties right)
    {
        if (left == null || right == null) return false;
        return String.Equals(left.Subtype, right.Subtype,
                             StringComparison.OrdinalIgnoreCase) &&
               left.Width == right.Width && left.Height == right.Height &&
               left.FrameRate.Numerator == right.FrameRate.Numerator &&
               left.FrameRate.Denominator == right.FrameRate.Denominator &&
               left.Bitrate == right.Bitrate &&
               left.ProfileId == right.ProfileId &&
               left.PixelAspectRatio.Numerator ==
                   right.PixelAspectRatio.Numerator &&
               left.PixelAspectRatio.Denominator ==
                   right.PixelAspectRatio.Denominator;
    }

    private static async Task<MediaFrameReader> StartPhotoPreviewReaderAsync(
        MediaCapture capture, int timeoutMs)
    {
        MediaFrameSource previewSource = null;
        int previewSourceScore = Int32.MinValue;
        foreach (KeyValuePair<string, MediaFrameSource> entry in
                 capture.FrameSources)
        {
            MediaFrameSource source = entry.Value;
            int score = source.Info.MediaStreamType ==
                MediaStreamType.VideoPreview ? 100 :
                source.Info.MediaStreamType == MediaStreamType.VideoRecord ?
                    50 : Int32.MinValue;
            foreach (MediaFrameFormat format in source.SupportedFormats)
            {
                string subtype = format.Subtype ?? "";
                if (subtype.Equals("MJPG",
                        StringComparison.OrdinalIgnoreCase) ||
                    subtype.Equals("MJPEG",
                        StringComparison.OrdinalIgnoreCase))
                    score += 20;
                else if (subtype.Equals("YUY2",
                             StringComparison.OrdinalIgnoreCase) ||
                         subtype.Equals("NV12",
                             StringComparison.OrdinalIgnoreCase))
                    score += 10;
            }
            Console.WriteLine(
                "{\"event\":\"frame_source\",\"id\":" +
                JsonString(source.Info.Id) + ",\"stream\":" +
                JsonString(source.Info.MediaStreamType.ToString()) +
                ",\"source_kind\":" +
                JsonString(source.Info.SourceKind.ToString()) +
                ",\"format_count\":" + source.SupportedFormats.Count +
                ",\"candidate_score\":" + score + "}");
            if (score > previewSourceScore)
            {
                previewSource = source;
                previewSourceScore = score;
            }
        }
        if (previewSource == null)
            throw new InvalidOperationException(
                "MediaCapture exposes no preview-capable MediaFrameSource; " +
                "use --photo-source preview or a UI preview sink");

        MediaFrameReader reader = await WithTimeout(
            ToTask(capture.CreateFrameReaderAsync(previewSource)), timeoutMs,
            "create frame-reader preview for photo");
        TaskCompletionSource<bool> firstFrame =
            new TaskCompletionSource<bool>();
        TypedEventHandler<MediaFrameReader, MediaFrameArrivedEventArgs> arrived =
            null;
        arrived = delegate(MediaFrameReader sender,
                           MediaFrameArrivedEventArgs args)
        {
            using (MediaFrameReference frame = sender.TryAcquireLatestFrame())
            {
                if (frame != null) firstFrame.TrySetResult(true);
            }
        };
        reader.FrameArrived += arrived;
        try
        {
            MediaFrameReaderStartStatus status = await WithTimeout(
                ToTask(reader.StartAsync()), timeoutMs,
                "start frame-reader preview for photo");
            if (status != MediaFrameReaderStartStatus.Success)
                throw new InvalidOperationException(
                    "Frame-reader preview failed to start: " + status);
            await WithTimeout(firstFrame.Task, timeoutMs,
                              "receive first preview frame before photo");
        }
        catch
        {
            reader.FrameArrived -= arrived;
            reader.Dispose();
            throw;
        }
        reader.FrameArrived -= arrived;
        return reader;
    }

    private static async Task<StorageFile> CreateOutputFileAsync(
        string outputPath, int timeoutMs)
    {
        string fullPath = Path.GetFullPath(outputPath);
        string directory = Path.GetDirectoryName(fullPath);
        if (String.IsNullOrEmpty(directory))
            throw new ArgumentException("Output path has no directory", outputPath);
        Directory.CreateDirectory(directory);
        StorageFolder folder = await WithTimeout(
            ToTask(StorageFolder.GetFolderFromPathAsync(directory)), timeoutMs,
            "open output folder");
        return await WithTimeout(ToTask(folder.CreateFileAsync(
                Path.GetFileName(fullPath),
                CreationCollisionOption.ReplaceExisting)),
            timeoutMs, "create output file");
    }

    private static string BuildSequencePath(string outputPath, int index)
    {
        string fullPath = Path.GetFullPath(outputPath);
        string directory = Path.GetDirectoryName(fullPath);
        string stem = Path.GetFileNameWithoutExtension(fullPath);
        string extension = Path.GetExtension(fullPath);
        return Path.Combine(directory, stem + "." + index.ToString("D4") +
                                       extension);
    }

    private static Task ToTask(IAsyncAction operation)
    {
        TaskCompletionSource<bool> completion =
            new TaskCompletionSource<bool>();
        operation.Completed = delegate(IAsyncAction action, AsyncStatus status)
        {
            if (status == AsyncStatus.Canceled)
            {
                completion.TrySetCanceled();
                return;
            }
            try
            {
                action.GetResults();
                completion.TrySetResult(true);
            }
            catch (Exception exception)
            {
                completion.TrySetException(exception);
            }
        };
        return completion.Task;
    }

    private static Task<T> ToTask<T>(IAsyncOperation<T> operation)
    {
        TaskCompletionSource<T> completion = new TaskCompletionSource<T>();
        operation.Completed = delegate(IAsyncOperation<T> action,
                                       AsyncStatus status)
        {
            if (status == AsyncStatus.Canceled)
            {
                completion.TrySetCanceled();
                return;
            }
            try
            {
                completion.TrySetResult(action.GetResults());
            }
            catch (Exception exception)
            {
                completion.TrySetException(exception);
            }
        };
        return completion.Task;
    }

    private static async Task WithTimeout(Task operation, int timeoutMs,
                                          string stage)
    {
        Task completed = await Task.WhenAny(operation, Task.Delay(timeoutMs));
        if (completed != operation)
            throw new TimeoutException(stage + " exceeded " + timeoutMs +
                                       " ms");
        await operation;
    }

    private static async Task<T> WithTimeout<T>(Task<T> operation,
                                                 int timeoutMs,
                                                 string stage)
    {
        Task completed = await Task.WhenAny(operation, Task.Delay(timeoutMs));
        if (completed != operation)
            throw new TimeoutException(stage + " exceeded " + timeoutMs +
                                       " ms");
        return await operation;
    }

    private static Options ParseOptions(string[] args)
    {
        Options options = new Options();
        List<string> positional = new List<string>();
        for (int index = 0; index < args.Length; ++index)
        {
            string arg = args[index];
            if (arg == "--help" || arg == "-h") options.Help = true;
            else if (arg == "--device")
                options.DeviceNeedle = NextValue(args, ref index, arg);
            else if (arg == "--list-devices") options.ListDevices = true;
            else if (arg == "--require-1080p") options.Require1080p = true;
            else if (arg == "--capture")
            {
                options.PhotoPath = "winrt_uvc_photo.jpg";
                options.RecordPath = "winrt_uvc_record.mp4";
                options.Require1080p = true;
            }
            else if (arg == "--photo")
                options.PhotoPath = NextValue(args, ref index, arg);
            else if (arg == "--photo-count")
                options.PhotoCount = PositiveInt(
                    NextValue(args, ref index, arg), arg);
            else if (arg == "--record")
            {
                if (options.RecordPath != null)
                    throw new ArgumentException(
                        "record output options are mutually exclusive");
                options.RecordPath = NextValue(args, ref index, arg);
            }
            else if (arg == "--record-profile-request")
            {
                if (options.RecordPath != null)
                    throw new ArgumentException(
                        "record output options are mutually exclusive");
                options.RecordPath = NextValue(args, ref index, arg);
                options.RecordProfileRequest = true;
            }
            else if (arg == "--record-camera")
            {
                if (options.RecordPath != null)
                    throw new ArgumentException(
                        "record output options are mutually exclusive");
                options.RecordPath = NextValue(args, ref index, arg);
                options.RecordColorSource = true;
            }
            else if (arg == "--width")
                options.Width = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--height")
                options.Height = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--fps")
                options.FramesPerSecond = NonNegativeInt(
                    NextValue(args, ref index, arg), arg);
            else if (arg == "--seconds")
                options.Seconds = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--timeout-ms")
                options.OperationTimeoutMs = PositiveInt(
                    NextValue(args, ref index, arg), arg);
            else if (arg == "--photo-source")
                options.PhotoSource = ParsePhotoSource(
                    NextValue(args, ref index, arg));
            else if (arg.StartsWith("-", StringComparison.Ordinal))
                throw new ArgumentException("Unknown option: " + arg);
            else positional.Add(arg);
        }
        if (positional.Count > 1)
            throw new ArgumentException("Too many positional arguments");
        if (positional.Count == 1) options.DeviceNeedle = positional[0];
        return options;
    }

    private static PhotoCaptureSource ParsePhotoSource(string value)
    {
        if (value.Equals("photo", StringComparison.OrdinalIgnoreCase))
            return PhotoCaptureSource.Photo;
        if (value.Equals("preview", StringComparison.OrdinalIgnoreCase))
            return PhotoCaptureSource.VideoPreview;
        if (value.Equals("auto", StringComparison.OrdinalIgnoreCase))
            return PhotoCaptureSource.Auto;
        throw new ArgumentException(
            "--photo-source must be auto, photo, or preview");
    }

    private static string NextValue(string[] args, ref int index,
                                    string option)
    {
        if (++index >= args.Length)
            throw new ArgumentException("Missing value after " + option);
        return args[index];
    }

    private static int PositiveInt(string value, string option)
    {
        int result;
        if (!Int32.TryParse(value, NumberStyles.None,
                            CultureInfo.InvariantCulture, out result) ||
            result <= 0)
            throw new ArgumentException(option + " requires a positive integer");
        return result;
    }

    private static int NonNegativeInt(string value, string option)
    {
        int result;
        if (!Int32.TryParse(value, NumberStyles.None,
                            CultureInfo.InvariantCulture, out result) ||
            result < 0)
            throw new ArgumentException(
                option + " requires a non-negative integer");
        return result;
    }

    private static void PrintUsage()
    {
        Console.WriteLine("Usage: winrt_uvc_acceptance.exe [device] [options]");
        Console.WriteLine("  --device NAME          friendly-name substring (default HBProbe)");
        Console.WriteLine("  --list-devices         enumerate cameras without opening one");
        Console.WriteLine("  --require-1080p        exit 2 unless Photo and H.264 Record match target");
        Console.WriteLine("  --capture              take photo and record using default output names");
        Console.WriteLine("  --photo PATH           capture an exact-resolution JPEG");
        Console.WriteLine("  --photo-count N        repeat photos in one MediaCapture session");
        Console.WriteLine("  --record PATH          capture an exact-resolution H.264 MP4");
        Console.WriteLine("  --record-profile-request PATH");
        Console.WriteLine("                         diagnostic direct H.264 MP4 profile request;");
        Console.WriteLine("                         skips SetMediaStreamPropertiesAsync");
        Console.WriteLine("  --record-camera PATH  record MP4 from an exact-resolution Color source");
        Console.WriteLine("                         (for example native MJPG plus host H.264 encode)");
        Console.WriteLine("  --width N              target width (default 1920)");
        Console.WriteLine("  --height N             target height (default 1080)");
        Console.WriteLine("  --fps N                exact native Record fps; 0 selects highest");
        Console.WriteLine("                         profile-request fps (default 25 when 0)");
        Console.WriteLine("  --seconds N            recording duration (default 5)");
        Console.WriteLine("  --timeout-ms N         per-operation deadline (default 10000)");
        Console.WriteLine("  --photo-source VALUE   photo, auto, or preview (default auto)");
        Console.WriteLine("stdout is JSON Lines; diagnostics are written to stderr.");
    }

    private static void PrintDevice(DeviceInformation device, bool matches)
    {
        Console.WriteLine(
            "{\"event\":\"device\",\"name\":" + JsonString(device.Name) +
            ",\"id\":" + JsonString(device.Id) +
            ",\"matches\":" + Bool(matches) + "}");
    }

    private static void PrintFormat(FormatInfo format)
    {
        Console.WriteLine(FormatJson("format", format));
    }

    private static string FormatJson(string eventName, FormatInfo format)
    {
        return "{\"event\":" + JsonString(eventName) +
            ",\"stream\":" + JsonString(format.Stream.ToString()) +
            ",\"index\":" + format.Index +
            ",\"runtime_type\":" + JsonString(format.RuntimeType) +
            ",\"type\":" + JsonString(format.Type) +
            ",\"subtype\":" + JsonString(format.Subtype) +
            ",\"width\":" + format.Width +
            ",\"height\":" + format.Height +
            ",\"fps_numerator\":" + format.FrameRateNumerator +
            ",\"fps_denominator\":" + format.FrameRateDenominator +
            ",\"fps\":" + Number(format.FramesPerSecond) +
            ",\"bitrate\":" + format.Bitrate +
            ",\"profile_id\":" + format.ProfileId + "}";
    }

    private static void PrintPhoto(PhotoResult result)
    {
        Console.WriteLine(
            "{\"event\":\"photo\",\"status\":\"ok\",\"path\":" +
            JsonString(result.Path) + ",\"bytes\":" + result.Bytes +
            ",\"width\":" + result.Width + ",\"height\":" +
            result.Height + ",\"elapsed_ms\":" +
            Number(result.ElapsedMs) + "}");
    }

    private static void PrintRecord(RecordResult result, FormatInfo source)
    {
        Console.WriteLine(
            "{\"event\":\"record\",\"status\":\"ok\",\"path\":" +
            JsonString(result.Path) + ",\"bytes\":" + result.Bytes +
            ",\"width\":" + result.Width + ",\"height\":" +
            result.Height + ",\"duration_s\":" +
            Number(result.DurationSeconds) + ",\"bitrate\":" +
            result.Bitrate + ",\"source_subtype\":" +
            JsonString(source.Subtype) + ",\"source_fps\":" +
            Number(source.FramesPerSecond) + ",\"elapsed_ms\":" +
            Number(result.ElapsedMs) + "}");
    }

    private static void PrintProfileRecordRequest(Options options,
                                                  int framesPerSecond)
    {
        Console.WriteLine(
            "{\"event\":\"record_request\",\"mode\":\"profile_request\"" +
            ",\"set_media_stream_properties\":false" +
            ",\"container\":\"MP4\",\"video_subtype\":\"H264\"" +
            ",\"width\":" + options.Width +
            ",\"height\":" + options.Height +
            ",\"fps\":" + framesPerSecond +
            ",\"bitrate\":" + ProfileRequestBitrate + "}");
    }

    private static void PrintProfileRequestedRecord(
        RecordResult result, int requestedWidth, int requestedHeight,
        int requestedFramesPerSecond, uint requestedBitrate)
    {
        Console.WriteLine(
            "{\"event\":\"record\",\"status\":\"ok\"" +
            ",\"mode\":\"profile_request\"" +
            ",\"set_media_stream_properties\":false,\"path\":" +
            JsonString(result.Path) + ",\"bytes\":" + result.Bytes +
            ",\"width\":" + result.Width + ",\"height\":" +
            result.Height + ",\"duration_s\":" +
            Number(result.DurationSeconds) + ",\"bitrate\":" +
            result.Bitrate + ",\"requested_width\":" + requestedWidth +
            ",\"requested_height\":" + requestedHeight +
            ",\"requested_fps\":" + requestedFramesPerSecond +
            ",\"requested_bitrate\":" + requestedBitrate +
            ",\"elapsed_ms\":" + Number(result.ElapsedMs) + "}");
    }

    private static string RecordMode(Options options)
    {
        if (options.RecordColorSource) return "camera_color_source";
        if (options.RecordProfileRequest) return "profile_request";
        return "enumerated_native";
    }

    private static void PrintColorRecordRequest(
        Options options, FormatInfo source, int framesPerSecond)
    {
        Console.WriteLine(
            "{\"event\":\"record_request\",\"mode\":\"camera_color_source\"" +
            ",\"set_media_stream_properties\":true" +
            ",\"container\":\"MP4\",\"video_subtype\":\"H264\"" +
            ",\"source_subtype\":" + JsonString(source.Subtype) +
            ",\"source_width\":" + source.Width +
            ",\"source_height\":" + source.Height +
            ",\"source_fps\":" + Number(source.FramesPerSecond) +
            ",\"width\":" + options.Width +
            ",\"height\":" + options.Height +
            ",\"fps\":" + framesPerSecond +
            ",\"bitrate\":" + ProfileRequestBitrate + "}");
    }

    private static void PrintColorRecord(
        RecordResult result, FormatInfo source,
        int requestedFramesPerSecond, uint requestedBitrate)
    {
        Console.WriteLine(
            "{\"event\":\"record\",\"status\":\"ok\"" +
            ",\"mode\":\"camera_color_source\"" +
            ",\"set_media_stream_properties\":true,\"path\":" +
            JsonString(result.Path) + ",\"bytes\":" + result.Bytes +
            ",\"width\":" + result.Width + ",\"height\":" +
            result.Height + ",\"duration_s\":" +
            Number(result.DurationSeconds) + ",\"bitrate\":" +
            result.Bitrate + ",\"source_subtype\":" +
            JsonString(source.Subtype) + ",\"source_width\":" +
            source.Width + ",\"source_height\":" + source.Height +
            ",\"source_fps\":" + Number(source.FramesPerSecond) +
            ",\"requested_fps\":" + requestedFramesPerSecond +
            ",\"requested_bitrate\":" + requestedBitrate +
            ",\"elapsed_ms\":" + Number(result.ElapsedMs) + "}");
    }

    private static void PrintError(string stage, Exception exception)
    {
        Console.WriteLine(
            "{\"event\":\"error\",\"stage\":" + JsonString(stage) +
            ",\"hresult\":" + JsonString(HexHResult(exception.HResult)) +
            ",\"type\":" + JsonString(exception.GetType().FullName) +
            ",\"message\":" + JsonString(exception.Message) + "}");
    }

    private static string FormatFpsRequirement(int fps)
    {
        return fps > 0 ? "@" + fps + "fps" : "";
    }

    private static string Bool(bool value)
    {
        return value ? "true" : "false";
    }

    private static string Number(double value)
    {
        return value.ToString("0.###", CultureInfo.InvariantCulture);
    }

    private static string HexHResult(int value)
    {
        return "0x" + unchecked((uint)value).ToString(
            "X8", CultureInfo.InvariantCulture);
    }

    private static string JsonString(string value)
    {
        if (value == null) return "null";
        StringBuilder builder = new StringBuilder(value.Length + 2);
        builder.Append('"');
        foreach (char character in value)
        {
            switch (character)
            {
                case '"': builder.Append("\\\""); break;
                case '\\': builder.Append("\\\\"); break;
                case '\b': builder.Append("\\b"); break;
                case '\f': builder.Append("\\f"); break;
                case '\n': builder.Append("\\n"); break;
                case '\r': builder.Append("\\r"); break;
                case '\t': builder.Append("\\t"); break;
                default:
                    if (character < 0x20)
                        builder.Append("\\u" + ((int)character).ToString("x4"));
                    else
                        builder.Append(character);
                    break;
            }
        }
        builder.Append('"');
        return builder.ToString();
    }
}
