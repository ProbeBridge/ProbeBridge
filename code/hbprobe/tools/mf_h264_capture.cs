using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using MediaFoundation;
using MediaFoundation.Alt;
using MediaFoundation.ReadWrite;

internal static class MfH264Capture
{
    private const int MfVersion = 0x00020070;
    private const int AllStreams = unchecked((int)0xfffffffe);
    private const int EFail = unchecked((int)0x80004005);
    private const int HResultTimeout = unchecked((int)0x800705b4);
    private const int CoInitMultithreaded = 0x0;

    private static readonly Guid VideoCaptureSource =
        new Guid("8ac3587a-4ae7-42d8-99e0-0a6013eef90f");
    private static readonly Guid H264Subtype =
        new Guid("34363248-0000-0010-8000-00aa00389b71");
    private static readonly Guid Yuy2Subtype =
        new Guid("32595559-0000-0010-8000-00aa00389b71");
    private static readonly Guid MjpgSubtype =
        new Guid("47504a4d-0000-0010-8000-00aa00389b71");

    [DllImport("ole32.dll")]
    private static extern int CoInitializeEx(IntPtr reserved, int coInit);

    [DllImport("ole32.dll")]
    private static extern void CoUninitialize();

    private sealed class Options
    {
        public string DeviceNeedle = "HBProbe";
        public string OutputPath = "hbprobe_capture.h264";
        public string SubtypeName = "h264";
        public Guid Subtype = H264Subtype;
        public bool OutputSpecified;
        public bool NoOutput;
        public int Seconds = 5;
        public int Loops = 1;
        public int FirstFrameTimeoutMs = 5000;
        public int CaptureTimeoutMs = 0;
        public int FlushTimeoutMs = 3000;
        public int CycleDelayMs = 250;
        public bool Help;
    }

    private sealed class CycleResult
    {
        public int Cycle;
        public string Status = "error";
        public string Stage = "initializing";
        public int HResult = EFail;
        public int FlushHResult;
        public string Device = "";
        public string SymbolicLink = "";
        public string Subtype = "";
        public int Stream = -1;
        public uint Width;
        public uint Height;
        public double FirstFrameMs = -1;
        public double ElapsedMs;
        public double FlushMs = -1;
        public double Fps;
        public double TimestampFps;
        public int Samples;
        public long Bytes;
        public string Output = "";
        public string Message = "";
    }

    [ComVisible(true)]
    [ClassInterface(ClassInterfaceType.None)]
    private sealed class SourceReaderCallback : IMFSourceReaderCallback, IDisposable
    {
        private readonly ManualResetEvent firstSampleEvent = new ManualResetEvent(false);
        private readonly ManualResetEvent completedEvent = new ManualResetEvent(false);
        private readonly ManualResetEvent flushEvent = new ManualResetEvent(false);
        private readonly ManualResetEvent idleEvent = new ManualResetEvent(true);
        private readonly object sync = new object();
        private readonly Stopwatch stopwatch = new Stopwatch();

        private IMFSourceReaderAsync reader;
        private FileStream output;
        private int streamIndex;
        private long durationMs;
        private int stopping;
        private int callbacksInFlight;
        private int errorHr;
        private int samples;
        private long bytes;
        private double firstFrameMs = -1;
        private double lastFrameMs = -1;
        private long firstTimestamp;
        private long lastTimestamp;
        private bool hasTimestamp;

        public int ErrorHResult { get { return Volatile.Read(ref errorHr); } }
        public int Samples { get { return Volatile.Read(ref samples); } }
        public long Bytes { get { return Interlocked.Read(ref bytes); } }
        public double FirstFrameMs { get { lock (sync) { return firstFrameMs; } } }
        public double ElapsedMs { get { return stopwatch.Elapsed.TotalMilliseconds; } }
        public double Fps
        {
            get
            {
                lock (sync)
                {
                    return samples > 1 && lastFrameMs > firstFrameMs ?
                        (samples - 1) * 1000.0 / (lastFrameMs - firstFrameMs) : 0;
                }
            }
        }
        public double TimestampFps
        {
            get
            {
                lock (sync)
                {
                    return samples > 1 && hasTimestamp && lastTimestamp > firstTimestamp ?
                        (samples - 1) * 10000000.0 / (lastTimestamp - firstTimestamp) : 0;
                }
            }
        }

        public void Attach(IMFSourceReader sourceReader, int selectedStream,
                           FileStream destination, int captureSeconds)
        {
            reader = (IMFSourceReaderAsync)sourceReader;
            streamIndex = selectedStream;
            output = destination;
            durationMs = checked((long)captureSeconds * 1000L);
        }

        public int Start()
        {
            stopwatch.Start();
            return RequestNextSample();
        }

        public int WaitForFirstOrDone(int timeoutMs)
        {
            return WaitHandle.WaitAny(
                new WaitHandle[] { firstSampleEvent, completedEvent }, timeoutMs);
        }

        public bool WaitForCompletion(int timeoutMs)
        {
            return completedEvent.WaitOne(timeoutMs);
        }

        public bool WaitForFlush(int timeoutMs)
        {
            return flushEvent.WaitOne(timeoutMs);
        }

        public bool WaitForIdle(int timeoutMs)
        {
            return idleEvent.WaitOne(timeoutMs);
        }

        public void Stop()
        {
            Interlocked.Exchange(ref stopping, 1);
        }

        public void Detach()
        {
            Stop();
            reader = null;
            output = null;
        }

        private int RequestNextSample()
        {
            IMFSourceReaderAsync current = reader;
            if (current == null || Volatile.Read(ref stopping) != 0)
                return 0;

            int hr = current.ReadSample(streamIndex, 0, IntPtr.Zero, IntPtr.Zero,
                                        IntPtr.Zero, IntPtr.Zero);
            if (hr < 0)
                Fail(hr);
            return hr;
        }

        private void EnterCallback()
        {
            if (Interlocked.Increment(ref callbacksInFlight) == 1)
                idleEvent.Reset();
        }

        private void LeaveCallback()
        {
            if (Interlocked.Decrement(ref callbacksInFlight) == 0)
                idleEvent.Set();
        }

        private void Fail(int hr)
        {
            if (hr >= 0) hr = EFail;
            Interlocked.CompareExchange(ref errorHr, hr, 0);
            Stop();
            completedEvent.Set();
        }

        private static int ExceptionHResult(Exception exception)
        {
            ExternalException external = exception as ExternalException;
            return external != null ? external.ErrorCode : exception.HResult;
        }

        public int OnReadSample(int hrStatus, int actualStreamIndex,
                                MF_SOURCE_READER_FLAG streamFlags,
                                long timestamp, IMFSample sample)
        {
            EnterCallback();
            try
            {
                if (hrStatus < 0)
                {
                    Fail(hrStatus);
                    return 0;
                }
                if ((streamFlags & MF_SOURCE_READER_FLAG.Error) != 0)
                {
                    Fail(EFail);
                    return 0;
                }
                if (actualStreamIndex != streamIndex)
                {
                    Fail(EFail);
                    return 0;
                }

                if (sample != null)
                    ProcessSample(sample, timestamp);

                if ((streamFlags & MF_SOURCE_READER_FLAG.EndOfStream) != 0 ||
                    stopwatch.ElapsedMilliseconds >= durationMs)
                {
                    Stop();
                    completedEvent.Set();
                    return 0;
                }

                RequestNextSample();
                return 0;
            }
            catch (Exception exception)
            {
                Fail(ExceptionHResult(exception));
                return 0;
            }
            finally
            {
                Release(sample);
                LeaveCallback();
            }
        }

        private void ProcessSample(IMFSample sample, long timestamp)
        {
            IMFMediaBuffer buffer = null;
            IntPtr data = IntPtr.Zero;
            bool locked = false;
            try
            {
                Check(sample.ConvertToContiguousBuffer(out buffer));
                int maximumLength;
                int currentLength;
                Check(buffer.GetCurrentLength(out currentLength));

                if (output != null)
                {
                    Check(buffer.Lock(out data, out maximumLength, out currentLength));
                    locked = true;
                    byte[] managed = new byte[currentLength];
                    Marshal.Copy(data, managed, 0, currentLength);
                    lock (sync)
                    {
                        if (output == null)
                            throw new ObjectDisposedException("capture output");
                        output.Write(managed, 0, managed.Length);
                    }
                }

                lock (sync)
                {
                    double nowMs = stopwatch.Elapsed.TotalMilliseconds;
                    if (firstFrameMs < 0)
                    {
                        firstFrameMs = nowMs;
                        firstTimestamp = timestamp;
                        hasTimestamp = true;
                        firstSampleEvent.Set();
                    }
                    lastFrameMs = nowMs;
                    lastTimestamp = timestamp;
                }

                Interlocked.Add(ref bytes, currentLength);
                Interlocked.Increment(ref samples);
            }
            finally
            {
                if (locked && buffer != null)
                    buffer.Unlock();
                Release(buffer);
            }
        }

        public int OnFlush(int flushedStreamIndex)
        {
            flushEvent.Set();
            return 0;
        }

        public int OnEvent(int eventStreamIndex, IMFMediaEvent mediaEvent)
        {
            Release(mediaEvent);
            return 0;
        }

        public void Dispose()
        {
            Detach();
            firstSampleEvent.Close();
            completedEvent.Close();
            flushEvent.Close();
            idleEvent.Close();
        }
    }

    private static void Check(int hr)
    {
        if (hr < 0) Marshal.ThrowExceptionForHR(hr);
    }

    private static void Release(object value)
    {
        if (value != null && Marshal.IsComObject(value))
            Marshal.ReleaseComObject(value);
    }

    private static int ExceptionHResult(Exception exception)
    {
        ExternalException external = exception as ExternalException;
        return external != null ? external.ErrorCode : exception.HResult;
    }

    private static string NextValue(string[] args, ref int index, string option)
    {
        if (index + 1 >= args.Length)
            throw new ArgumentException("Missing value for " + option);
        return args[++index];
    }

    private static int PositiveInt(string value, string option)
    {
        int result;
        if (!int.TryParse(value, NumberStyles.Integer, CultureInfo.InvariantCulture,
                          out result) || result <= 0)
            throw new ArgumentException(option + " must be a positive integer");
        return result;
    }

    private static void SetSubtype(Options options, string value)
    {
        string normalized = value.ToLowerInvariant();
        if (normalized == "h264")
        {
            options.SubtypeName = normalized;
            options.Subtype = H264Subtype;
        }
        else if (normalized == "yuy2")
        {
            options.SubtypeName = normalized;
            options.Subtype = Yuy2Subtype;
        }
        else if (normalized == "mjpg" || normalized == "mjpeg")
        {
            options.SubtypeName = "mjpg";
            options.Subtype = MjpgSubtype;
        }
        else
        {
            throw new ArgumentException(
                "--subtype must be h264, yuy2, mjpg, or mjpeg");
        }
    }

    private static Options ParseOptions(string[] args)
    {
        Options options = new Options();
        List<string> positional = new List<string>();
        for (int index = 0; index < args.Length; ++index)
        {
            string arg = args[index];
            if (arg == "--help" || arg == "-h") options.Help = true;
            else if (arg == "--device") options.DeviceNeedle = NextValue(args, ref index, arg);
            else if (arg == "--output")
            {
                options.OutputPath = NextValue(args, ref index, arg);
                options.OutputSpecified = true;
            }
            else if (arg == "--no-output") options.NoOutput = true;
            else if (arg == "--subtype") SetSubtype(options, NextValue(args, ref index, arg));
            else if (arg == "--seconds") options.Seconds = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--loops") options.Loops = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--first-frame-timeout-ms") options.FirstFrameTimeoutMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--capture-timeout-ms") options.CaptureTimeoutMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--flush-timeout-ms") options.FlushTimeoutMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--cycle-delay-ms") options.CycleDelayMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg.StartsWith("-", StringComparison.Ordinal))
                throw new ArgumentException("Unknown option: " + arg);
            else positional.Add(arg);
        }

        if (positional.Count > 3)
            throw new ArgumentException("Too many positional arguments");
        if (positional.Count > 0) options.DeviceNeedle = positional[0];
        if (positional.Count > 1)
        {
            options.OutputPath = positional[1];
            options.OutputSpecified = true;
        }
        if (positional.Count > 2) options.Seconds = PositiveInt(positional[2], "seconds");
        if ((options.SubtypeName == "yuy2" ||
             options.SubtypeName == "mjpg") && !options.OutputSpecified)
            options.NoOutput = true;
        if (options.CaptureTimeoutMs == 0)
            options.CaptureTimeoutMs = checked(options.Seconds * 1000 + 3000);
        return options;
    }

    private static void PrintUsage()
    {
        Console.WriteLine("Usage: mf_h264_capture.exe [device [output [seconds]]] [options]");
        Console.WriteLine("  --device NAME                    friendly-name substring (default HBProbe)");
        Console.WriteLine("  --subtype h264|yuy2|mjpg         native subtype to capture (default h264)");
        Console.WriteLine("  --output PATH                    optional raw sample output path");
        Console.WriteLine("  --no-output                      collect statistics without writing samples");
        Console.WriteLine("  --seconds N                      capture duration per cycle (default 5)");
        Console.WriteLine("  --loops N                        fresh enumerate/open/close cycles (default 1)");
        Console.WriteLine("  --first-frame-timeout-ms N       first sample deadline (default 5000)");
        Console.WriteLine("  --capture-timeout-ms N           completion deadline after first sample");
        Console.WriteLine("  --flush-timeout-ms N             OnFlush/idle deadline (default 3000)");
        Console.WriteLine("  --cycle-delay-ms N               delay between cycles (default 250)");
        Console.WriteLine("stdout is JSON Lines; diagnostics are written to stderr.");
    }

    private static string OutputForCycle(Options options, int cycle)
    {
        if (options.NoOutput) return "";
        string fullPath = Path.GetFullPath(options.OutputPath);
        if (options.Loops == 1) return fullPath;
        string directory = Path.GetDirectoryName(fullPath);
        string stem = Path.GetFileNameWithoutExtension(fullPath);
        string extension = Path.GetExtension(fullPath);
        return Path.Combine(directory, stem + ".cycle" +
                            cycle.ToString("D4", CultureInfo.InvariantCulture) +
                            extension);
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

    private static string HexHResult(int hr)
    {
        return "0x" + unchecked((uint)hr).ToString("X8", CultureInfo.InvariantCulture);
    }

    private static void PrintCycle(CycleResult result)
    {
        Console.WriteLine(
            "{\"event\":\"cycle\",\"cycle\":" + result.Cycle +
            ",\"status\":" + JsonString(result.Status) +
            ",\"stage\":" + JsonString(result.Stage) +
            ",\"hresult\":" + JsonString(HexHResult(result.HResult)) +
            ",\"flush_hresult\":" + JsonString(HexHResult(result.FlushHResult)) +
            ",\"device\":" + JsonString(result.Device) +
            ",\"symbolic_link\":" + JsonString(result.SymbolicLink) +
            ",\"subtype\":" + JsonString(result.Subtype) +
            ",\"stream\":" + result.Stream +
            ",\"width\":" + result.Width +
            ",\"height\":" + result.Height +
            ",\"first_frame_ms\":" + result.FirstFrameMs.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"elapsed_ms\":" + result.ElapsedMs.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"flush_ms\":" + result.FlushMs.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"fps\":" + result.Fps.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"timestamp_fps\":" + result.TimestampFps.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"samples\":" + result.Samples +
            ",\"bytes\":" + result.Bytes +
            ",\"output\":" + JsonString(result.Output) +
            ",\"message\":" + JsonString(result.Message) + "}");
    }

    private static CycleResult RunCycle(Options options, int cycle)
    {
        CycleResult result = new CycleResult();
        result.Cycle = cycle;
        result.Subtype = options.SubtypeName;
        result.Output = OutputForCycle(options, cycle);

        IMFAttributes enumerationAttributes = null;
        IMFAttributes readerAttributes = null;
        IMFActivate[] devices = null;
        IMFActivate selected = null;
        IMFMediaSource source = null;
        IMFSourceReader reader = null;
        IMFMediaType chosen = null;
        SourceReaderCallback callback = null;
        FileStream output = null;
        bool sourceNeedsShutdown = false;
        Stopwatch cycleWatch = Stopwatch.StartNew();

        try
        {
            result.Stage = "enumerate";
            Check(MFExtern.MFCreateAttributes(out enumerationAttributes, 1));
            Check(enumerationAttributes.SetGUID(
                MFAttributesClsid.MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                VideoCaptureSource));

            int deviceCount;
            Check(MFExtern.MFEnumDeviceSources(enumerationAttributes, out devices,
                                               out deviceCount));
            if (devices != null)
            foreach (IMFActivate device in devices)
            {
                string name;
                int length;
                Check(device.GetAllocatedString(
                    MFAttributesClsid.MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
                    out name, out length));
                Console.Error.WriteLine("cycle {0}: camera: {1}", cycle, name);
                if (selected == null &&
                    name.IndexOf(options.DeviceNeedle,
                                 StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    selected = device;
                    result.Device = name;
                    string symbolicLink;
                    int symbolicLength;
                    Check(device.GetAllocatedString(
                        MFAttributesClsid.MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                        out symbolicLink, out symbolicLength));
                    result.SymbolicLink = symbolicLink;
                }
            }
            if (selected == null)
                throw new InvalidOperationException("Camera not found: " +
                                                    options.DeviceNeedle);

            result.Stage = "activate";
            object activated;
            Check(selected.ActivateObject(typeof(IMFMediaSource).GUID,
                                          out activated));
            source = (IMFMediaSource)activated;
            sourceNeedsShutdown = true;

            result.Stage = "create_reader";
            callback = new SourceReaderCallback();
            Check(MFExtern.MFCreateAttributes(out readerAttributes, 2));
            Check(readerAttributes.SetUnknown(
                MFAttributesClsid.MF_SOURCE_READER_ASYNC_CALLBACK, callback));
            Check(readerAttributes.SetUINT32(
                MFAttributesClsid.MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN,
                1));
            Check(MFExtern.MFCreateSourceReaderFromMediaSource(
                source, readerAttributes, out reader));

            // Windows capture sources often enable a default preview stream. Turn
            // every stream off first so this test opens only the requested pin.
            result.Stage = "deselect_all";
            Check(reader.SetStreamSelection(AllStreams, false));

            result.Stage = "find_subtype";
            int chosenStream = -1;
            for (int streamIndex = 0; streamIndex < 16; ++streamIndex)
            {
                for (int typeIndex = 0; ; ++typeIndex)
                {
                    IMFMediaType mediaType;
                    int hr = reader.GetNativeMediaType(streamIndex, typeIndex,
                                                       out mediaType);
                    if (hr < 0) break;
                    try
                    {
                        Guid subtype;
                        Check(mediaType.GetGUID(MFAttributesClsid.MF_MT_SUBTYPE,
                                                out subtype));
                        long packedSize = 0;
                        mediaType.GetUINT64(MFAttributesClsid.MF_MT_FRAME_SIZE,
                                            out packedSize);
                        uint width = (uint)((ulong)packedSize >> 32);
                        uint height = (uint)packedSize;
                        Console.Error.WriteLine(
                            "cycle {0}: stream[{1}] native[{2}]: {3} {4}x{5}",
                            cycle, streamIndex, typeIndex, subtype, width, height);
                        if (subtype == options.Subtype && chosen == null)
                        {
                            chosen = mediaType;
                            mediaType = null;
                            chosenStream = streamIndex;
                            result.Stream = streamIndex;
                            result.Width = width;
                            result.Height = height;
                        }
                    }
                    finally
                    {
                        Release(mediaType);
                    }
                }
            }
            if (chosen == null)
                throw new InvalidOperationException(
                    "No native " + options.SubtypeName + " media type was exposed");

            result.Stage = "select_subtype";
            Check(reader.SetStreamSelection(chosenStream, true));
            Check(reader.SetCurrentMediaType(chosenStream, IntPtr.Zero, chosen));

            if (!options.NoOutput)
            {
                string outputDirectory = Path.GetDirectoryName(result.Output);
                if (!String.IsNullOrEmpty(outputDirectory))
                    Directory.CreateDirectory(outputDirectory);
                output = new FileStream(result.Output, FileMode.Create,
                                        FileAccess.Write, FileShare.Read);
            }
            callback.Attach(reader, chosenStream, output, options.Seconds);

            result.Stage = "capture";
            Check(callback.Start());
            int firstWait = callback.WaitForFirstOrDone(options.FirstFrameTimeoutMs);
            if (firstWait == WaitHandle.WaitTimeout)
            {
                result.Stage = "first_frame_timeout";
                result.HResult = HResultTimeout;
            }
            else if (firstWait == 1 && callback.Samples == 0)
            {
                result.Stage = "read_sample";
                result.HResult = callback.ErrorHResult != 0 ?
                    callback.ErrorHResult : EFail;
            }
            else if (!callback.WaitForCompletion(options.CaptureTimeoutMs))
            {
                result.Stage = "capture_timeout";
                result.HResult = HResultTimeout;
            }
            else if (callback.ErrorHResult < 0)
            {
                result.Stage = "read_sample";
                result.HResult = callback.ErrorHResult;
            }
            else if (callback.Samples == 0)
            {
                result.Stage = "no_samples";
                result.HResult = EFail;
            }
            else
            {
                result.Status = "ok";
                result.Stage = "complete";
                result.HResult = 0;
            }
        }
        catch (Exception exception)
        {
            result.HResult = ExceptionHResult(exception);
            result.Message = exception.Message;
        }
        finally
        {
            if (callback != null)
                callback.Stop();

            if (reader != null)
            {
                Stopwatch flushWatch = Stopwatch.StartNew();
                try
                {
                    result.FlushHResult = reader.Flush(AllStreams);
                    if (result.FlushHResult >= 0 && callback != null &&
                        !callback.WaitForFlush(options.FlushTimeoutMs))
                        result.FlushHResult = HResultTimeout;
                    if (callback != null &&
                        !callback.WaitForIdle(options.FlushTimeoutMs) &&
                        result.FlushHResult >= 0)
                        result.FlushHResult = HResultTimeout;
                }
                catch (Exception exception)
                {
                    result.FlushHResult = ExceptionHResult(exception);
                }
                flushWatch.Stop();
                result.FlushMs = flushWatch.Elapsed.TotalMilliseconds;
                if (result.FlushHResult < 0 && result.HResult >= 0)
                {
                    result.Status = "error";
                    result.Stage = "flush";
                    result.HResult = result.FlushHResult;
                }
                if (callback != null) callback.Detach();
                Release(reader);
                reader = null;
            }

            if (output != null)
            {
                try { output.Flush(); } catch { }
                output.Dispose();
            }
            if (callback != null)
            {
                result.FirstFrameMs = callback.FirstFrameMs;
                result.Samples = callback.Samples;
                result.Bytes = callback.Bytes;
                result.Fps = callback.Fps;
                result.TimestampFps = callback.TimestampFps;
                callback.Dispose();
            }

            Release(chosen);
            chosen = null;

            // DISCONNECT_MEDIASOURCE_ON_SHUTDOWN makes this application the
            // unambiguous owner of IMFMediaSource::Shutdown.
            if (source != null && sourceNeedsShutdown)
            {
                try
                {
                    int shutdownHr = source.Shutdown();
                    if (shutdownHr < 0 && result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "source_shutdown";
                        result.HResult = shutdownHr;
                    }
                }
                catch (Exception exception)
                {
                    if (result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "source_shutdown";
                        result.HResult = ExceptionHResult(exception);
                    }
                }
            }
            if (selected != null)
            {
                try
                {
                    int shutdownHr = selected.ShutdownObject();
                    if (shutdownHr < 0 && result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "activation_shutdown";
                        result.HResult = shutdownHr;
                    }
                }
                catch (Exception exception)
                {
                    if (result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "activation_shutdown";
                        result.HResult = ExceptionHResult(exception);
                    }
                }
            }

            Release(source);
            Release(readerAttributes);
            Release(enumerationAttributes);
            if (devices != null)
                foreach (IMFActivate device in devices) Release(device);

            cycleWatch.Stop();
            result.ElapsedMs = cycleWatch.Elapsed.TotalMilliseconds;
            GC.KeepAlive(callback);
        }

        return result;
    }

    public static int Main(string[] args)
    {
        Options options;
        try
        {
            options = ParseOptions(args);
        }
        catch (Exception exception)
        {
            Console.Error.WriteLine(exception.Message);
            PrintUsage();
            return 64;
        }

        if (options.Help)
        {
            PrintUsage();
            return 0;
        }

        bool comInitialized = false;
        bool mfStarted = false;
        int passed = 0;
        int failed = 0;
        Stopwatch runWatch = Stopwatch.StartNew();
        try
        {
            int comHr = CoInitializeEx(IntPtr.Zero, CoInitMultithreaded);
            Check(comHr);
            comInitialized = true;
            Check(MFExtern.MFStartup(MfVersion, MFStartup.Full));
            mfStarted = true;

            for (int cycle = 1; cycle <= options.Loops; ++cycle)
            {
                CycleResult result = RunCycle(options, cycle);
                PrintCycle(result);
                if (result.HResult >= 0 && result.Status == "ok") passed++;
                else failed++;
                if (cycle != options.Loops)
                    Thread.Sleep(options.CycleDelayMs);
            }
        }
        catch (Exception exception)
        {
            failed++;
            Console.Error.WriteLine(exception);
        }
        finally
        {
            if (mfStarted) MFExtern.MFShutdown();
            if (comInitialized) CoUninitialize();
        }

        runWatch.Stop();
        Console.WriteLine(
            "{\"event\":\"summary\",\"loops\":" + options.Loops +
            ",\"passed\":" + passed +
            ",\"failed\":" + failed +
            ",\"elapsed_ms\":" +
            runWatch.Elapsed.TotalMilliseconds.ToString("0.###", CultureInfo.InvariantCulture) +
            "}");
        return failed == 0 ? 0 : 1;
    }
}
