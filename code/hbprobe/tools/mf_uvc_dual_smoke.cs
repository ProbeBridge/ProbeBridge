using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using MediaFoundation;
using MediaFoundation.Alt;
using MediaFoundation.ReadWrite;

internal static class MfUvcDualSmoke
{
    private const int MfVersion = 0x00020070;
    private const int AllStreams = unchecked((int)0xfffffffe);
    private const int EFail = unchecked((int)0x80004005);
    private const int HResultTimeout = unchecked((int)0x800705b4);
    private const int CoInitMultithreaded = 0;

    private static readonly Guid VideoCaptureSource =
        new Guid("8ac3587a-4ae7-42d8-99e0-0a6013eef90f");
    private static readonly Guid H264Subtype =
        new Guid("34363248-0000-0010-8000-00aa00389b71");
    private static readonly Guid Yuy2Subtype =
        new Guid("32595559-0000-0010-8000-00aa00389b71");

    [DllImport("ole32.dll")]
    private static extern int CoInitializeEx(IntPtr reserved, int coInit);

    [DllImport("ole32.dll")]
    private static extern void CoUninitialize();

    private sealed class Options
    {
        public string DeviceNeedle = "HBProbe";
        public int Seconds = 2;
        public int Loops = 1;
        public int FirstFrameTimeoutMs = 5000;
        public int FlushTimeoutMs = 3000;
        public int H264TailMs = 1000;
        public int CycleDelayMs = 250;
        public bool Help;
    }

    private sealed class NativeChoice
    {
        public int StreamIndex = -1;
        public uint Width;
        public uint Height;
        public IMFMediaType MediaType;
    }

    private sealed class StreamSnapshot
    {
        public string Name = "";
        public int Stream = -1;
        public int HResult;
        public int FlushHResult;
        public int Samples;
        public long Bytes;
        public double FirstFrameMs = -1;
        public double Fps;
        public double TimestampFps;
        public double FlushMs = -1;
    }

    private sealed class CycleResult
    {
        public int Cycle;
        public string Status = "error";
        public string Stage = "initializing";
        public int HResult = EFail;
        public string Device = "";
        public string SymbolicLink = "";
        public double ElapsedMs;
        public int H264SamplesAfterPreviewFlush;
        public string Message = "";
        public StreamSnapshot Preview = new StreamSnapshot { Name = "preview_yuy2" };
        public StreamSnapshot H264 = new StreamSnapshot { Name = "record_h264" };
    }

    private sealed class StreamState : IDisposable
    {
        public readonly string Name;
        public readonly ManualResetEvent ReadyEvent = new ManualResetEvent(false);
        public readonly ManualResetEvent FlushEvent = new ManualResetEvent(false);
        public readonly ManualResetEvent IdleEvent = new ManualResetEvent(true);
        public readonly object Sync = new object();

        public int Index;
        public int ErrorHr;
        public int FlushHr;
        public int FlushAttempted;
        public double FlushMs = -1;
        public int Samples;
        public long Bytes;
        public int Stopping;
        public int CallbacksInFlight;
        public double FirstFrameMs = -1;
        public double LastFrameMs = -1;
        public long FirstTimestamp;
        public long LastTimestamp;
        public bool HasTimestamp;

        public StreamState(string name, int index)
        {
            Name = name;
            Index = index;
        }

        public void EnterCallback()
        {
            if (Interlocked.Increment(ref CallbacksInFlight) == 1)
                IdleEvent.Reset();
        }

        public void LeaveCallback()
        {
            if (Interlocked.Decrement(ref CallbacksInFlight) == 0)
                IdleEvent.Set();
        }

        public void Stop()
        {
            Interlocked.Exchange(ref Stopping, 1);
        }

        public void Fail(int hr)
        {
            if (hr >= 0) hr = EFail;
            Interlocked.CompareExchange(ref ErrorHr, hr, 0);
            Stop();
            ReadyEvent.Set();
        }

        public StreamSnapshot Snapshot()
        {
            StreamSnapshot snapshot = new StreamSnapshot();
            snapshot.Name = Name;
            snapshot.Stream = Index;
            snapshot.HResult = Volatile.Read(ref ErrorHr);
            snapshot.FlushHResult = Volatile.Read(ref FlushHr);
            snapshot.Samples = Volatile.Read(ref Samples);
            snapshot.Bytes = Interlocked.Read(ref Bytes);
            lock (Sync)
            {
                snapshot.FirstFrameMs = FirstFrameMs;
                snapshot.Fps = Samples > 1 && LastFrameMs > FirstFrameMs ?
                    (Samples - 1) * 1000.0 / (LastFrameMs - FirstFrameMs) : 0;
            snapshot.TimestampFps = Samples > 1 && HasTimestamp &&
                    LastTimestamp > FirstTimestamp ?
                    (Samples - 1) * 10000000.0 /
                    (LastTimestamp - FirstTimestamp) : 0;
                snapshot.FlushMs = FlushMs;
            }
            return snapshot;
        }

        public void Dispose()
        {
            ReadyEvent.Close();
            FlushEvent.Close();
            IdleEvent.Close();
        }
    }

    [ComVisible(true)]
    [ClassInterface(ClassInterfaceType.None)]
    private sealed class DualCallback : IMFSourceReaderCallback, IDisposable
    {
        private readonly Stopwatch stopwatch = new Stopwatch();
        private IMFSourceReaderAsync reader;
        private StreamState preview;
        private StreamState h264;

        public void Attach(IMFSourceReader sourceReader,
                           int previewStream, int h264Stream)
        {
            reader = (IMFSourceReaderAsync)sourceReader;
            preview = new StreamState("preview_yuy2", previewStream);
            h264 = new StreamState("record_h264", h264Stream);
        }

        public StreamState Preview { get { return preview; } }
        public StreamState H264 { get { return h264; } }

        public void StartBoth()
        {
            stopwatch.Start();
            RequestNext(preview);
            RequestNext(h264);
        }

        private StreamState Find(int streamIndex)
        {
            if (preview != null && preview.Index == streamIndex) return preview;
            if (h264 != null && h264.Index == streamIndex) return h264;
            return null;
        }

        private int RequestNext(StreamState state)
        {
            IMFSourceReaderAsync current = reader;
            if (current == null || state == null ||
                Volatile.Read(ref state.Stopping) != 0)
                return 0;

            int hr = current.ReadSample(state.Index, 0, IntPtr.Zero, IntPtr.Zero,
                                        IntPtr.Zero, IntPtr.Zero);
            if (hr < 0) state.Fail(hr);
            return hr;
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
            StreamState state = Find(actualStreamIndex);
            if (state == null)
            {
                Release(sample);
                return 0;
            }

            state.EnterCallback();
            try
            {
                if (hrStatus < 0)
                {
                    state.Fail(hrStatus);
                    return 0;
                }
                if ((streamFlags & MF_SOURCE_READER_FLAG.Error) != 0)
                {
                    state.Fail(EFail);
                    return 0;
                }

                if (sample != null)
                    CountSample(state, sample, timestamp);

                if ((streamFlags & MF_SOURCE_READER_FLAG.EndOfStream) != 0)
                {
                    state.Stop();
                    return 0;
                }

                RequestNext(state);
                return 0;
            }
            catch (Exception exception)
            {
                state.Fail(ExceptionHResult(exception));
                return 0;
            }
            finally
            {
                Release(sample);
                state.LeaveCallback();
            }
        }

        private void CountSample(StreamState state, IMFSample sample,
                                 long timestamp)
        {
            IMFMediaBuffer buffer = null;
            try
            {
                Check(sample.ConvertToContiguousBuffer(out buffer));
                int currentLength;
                Check(buffer.GetCurrentLength(out currentLength));
                int sampleNumber = Interlocked.Increment(ref state.Samples);
                Interlocked.Add(ref state.Bytes, currentLength);
                lock (state.Sync)
                {
                    double now = stopwatch.Elapsed.TotalMilliseconds;
                    if (sampleNumber == 1)
                    {
                        state.FirstFrameMs = now;
                        state.FirstTimestamp = timestamp;
                        state.HasTimestamp = true;
                        state.ReadyEvent.Set();
                    }
                    state.LastFrameMs = now;
                    state.LastTimestamp = timestamp;
                }
            }
            finally
            {
                Release(buffer);
            }
        }

        public int OnFlush(int streamIndex)
        {
            StreamState state = Find(streamIndex);
            if (state != null) state.FlushEvent.Set();
            return 0;
        }

        public int OnEvent(int streamIndex, IMFMediaEvent mediaEvent)
        {
            Release(mediaEvent);
            return 0;
        }

        public void Detach()
        {
            if (preview != null) preview.Stop();
            if (h264 != null) h264.Stop();
            reader = null;
        }

        public void Dispose()
        {
            Detach();
            if (preview != null) preview.Dispose();
            if (h264 != null) h264.Dispose();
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

    private static int PositiveInt(string value, string option)
    {
        int parsed;
        if (!Int32.TryParse(value, NumberStyles.Integer,
                            CultureInfo.InvariantCulture, out parsed) || parsed <= 0)
            throw new ArgumentException(option + " must be a positive integer");
        return parsed;
    }

    private static string NextValue(string[] args, ref int index, string option)
    {
        if (++index >= args.Length)
            throw new ArgumentException("Missing value for " + option);
        return args[index];
    }

    private static Options ParseOptions(string[] args)
    {
        Options options = new Options();
        for (int index = 0; index < args.Length; ++index)
        {
            string arg = args[index];
            if (arg == "--help" || arg == "-h") options.Help = true;
            else if (arg == "--device") options.DeviceNeedle = NextValue(args, ref index, arg);
            else if (arg == "--seconds") options.Seconds = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--loops") options.Loops = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--first-frame-timeout-ms") options.FirstFrameTimeoutMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--flush-timeout-ms") options.FlushTimeoutMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--h264-tail-ms") options.H264TailMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else if (arg == "--cycle-delay-ms") options.CycleDelayMs = PositiveInt(NextValue(args, ref index, arg), arg);
            else throw new ArgumentException("Unknown option: " + arg);
        }
        return options;
    }

    private static void PrintUsage()
    {
        Console.WriteLine("Usage: mf_uvc_dual_smoke.exe [options]");
        Console.WriteLine("  --device NAME                    friendly-name substring (default HBProbe)");
        Console.WriteLine("  --seconds N                      simultaneous capture duration (default 2)");
        Console.WriteLine("  --loops N                        fresh MediaSource cycles (default 1)");
        Console.WriteLine("  --first-frame-timeout-ms N       deadline for both first samples (default 5000)");
        Console.WriteLine("  --flush-timeout-ms N             per-stream OnFlush deadline (default 3000)");
        Console.WriteLine("  --h264-tail-ms N                 H.264 run time after Preview Flush (default 1000)");
        Console.WriteLine("stdout is JSON Lines; diagnostics are written to stderr.");
    }

    private static bool WaitReady(StreamState state, Stopwatch deadline,
                                  int timeoutMs)
    {
        int remaining = timeoutMs - (int)deadline.ElapsedMilliseconds;
        return remaining > 0 && state.ReadyEvent.WaitOne(remaining);
    }

    private static int FlushOne(IMFSourceReader reader, StreamState state,
                                int timeoutMs, out double elapsedMs)
    {
        Stopwatch watch = Stopwatch.StartNew();
        Interlocked.Exchange(ref state.FlushAttempted, 1);
        state.Stop();
        int hr;
        try
        {
            hr = reader.Flush(state.Index);
            if (hr >= 0 && !state.FlushEvent.WaitOne(timeoutMs))
                hr = HResultTimeout;
            if (!state.IdleEvent.WaitOne(timeoutMs) && hr >= 0)
                hr = HResultTimeout;
        }
        catch (Exception exception)
        {
            hr = ExceptionHResult(exception);
        }
        watch.Stop();
        elapsedMs = watch.Elapsed.TotalMilliseconds;
        state.FlushHr = hr;
        state.FlushMs = elapsedMs;
        return hr;
    }

    private static CycleResult RunCycle(Options options, int cycle)
    {
        CycleResult result = new CycleResult();
        result.Cycle = cycle;
        Stopwatch cycleWatch = Stopwatch.StartNew();

        IMFAttributes enumerationAttributes = null;
        IMFAttributes readerAttributes = null;
        IMFActivate[] devices = null;
        IMFActivate selected = null;
        IMFMediaSource source = null;
        IMFSourceReader reader = null;
        NativeChoice previewChoice = new NativeChoice();
        NativeChoice h264Choice = new NativeChoice();
        DualCallback callback = null;
        bool sourceNeedsShutdown = false;

        try
        {
            result.Stage = "enumerate";
            Check(MFExtern.MFCreateAttributes(out enumerationAttributes, 1));
            Check(enumerationAttributes.SetGUID(
                MFAttributesClsid.MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                VideoCaptureSource));
            int deviceCount;
            Check(MFExtern.MFEnumDeviceSources(enumerationAttributes,
                                               out devices, out deviceCount));
            if (devices != null)
            foreach (IMFActivate device in devices)
            {
                string name;
                int length;
                Check(device.GetAllocatedString(
                    MFAttributesClsid.MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,
                    out name, out length));
                Console.Error.WriteLine("cycle {0}: camera: {1}", cycle, name);
                if (selected == null && name.IndexOf(
                        options.DeviceNeedle,
                        StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    selected = device;
                    result.Device = name;
                    int symbolicLength;
                    Check(device.GetAllocatedString(
                        MFAttributesClsid.MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                        out result.SymbolicLink, out symbolicLength));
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
            callback = new DualCallback();
            Check(MFExtern.MFCreateAttributes(out readerAttributes, 2));
            Check(readerAttributes.SetUnknown(
                MFAttributesClsid.MF_SOURCE_READER_ASYNC_CALLBACK, callback));
            Check(readerAttributes.SetUINT32(
                MFAttributesClsid.MF_SOURCE_READER_DISCONNECT_MEDIASOURCE_ON_SHUTDOWN,
                1));
            Check(MFExtern.MFCreateSourceReaderFromMediaSource(
                source, readerAttributes, out reader));
            Check(reader.SetStreamSelection(AllStreams, false));

            result.Stage = "find_streams";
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

                        NativeChoice destination = null;
                        if (subtype == Yuy2Subtype && previewChoice.MediaType == null)
                            destination = previewChoice;
                        else if (subtype == H264Subtype && h264Choice.MediaType == null)
                            destination = h264Choice;
                        if (destination != null)
                        {
                            destination.MediaType = mediaType;
                            mediaType = null;
                            destination.StreamIndex = streamIndex;
                            destination.Width = width;
                            destination.Height = height;
                        }
                    }
                    finally
                    {
                        Release(mediaType);
                    }
                }
            }
            if (previewChoice.MediaType == null || h264Choice.MediaType == null)
                throw new InvalidOperationException(
                    "Both native YUY2 Preview and H.264 streams are required");
            if (previewChoice.StreamIndex == h264Choice.StreamIndex)
                throw new InvalidOperationException(
                    "YUY2 and H.264 resolved to the same stream index");

            result.Stage = "select_streams";
            Check(reader.SetStreamSelection(previewChoice.StreamIndex, true));
            Check(reader.SetCurrentMediaType(previewChoice.StreamIndex,
                                             IntPtr.Zero, previewChoice.MediaType));
            Check(reader.SetStreamSelection(h264Choice.StreamIndex, true));
            Check(reader.SetCurrentMediaType(h264Choice.StreamIndex,
                                             IntPtr.Zero, h264Choice.MediaType));
            callback.Attach(reader, previewChoice.StreamIndex,
                            h264Choice.StreamIndex);

            result.Stage = "first_frames";
            callback.StartBoth();
            Stopwatch readyDeadline = Stopwatch.StartNew();
            bool previewReady = WaitReady(callback.Preview, readyDeadline,
                                          options.FirstFrameTimeoutMs);
            bool h264Ready = WaitReady(callback.H264, readyDeadline,
                                       options.FirstFrameTimeoutMs);
            if (!previewReady || !h264Ready)
            {
                result.HResult = HResultTimeout;
                result.Stage = "first_frame_timeout";
            }
            else if (callback.Preview.ErrorHr < 0)
            {
                result.HResult = callback.Preview.ErrorHr;
                result.Stage = "preview_read";
            }
            else if (callback.H264.ErrorHr < 0)
            {
                result.HResult = callback.H264.ErrorHr;
                result.Stage = "h264_read";
            }
            else
            {
                result.Stage = "simultaneous_capture";
                Thread.Sleep(checked(options.Seconds * 1000));

                result.Stage = "flush_preview";
                double previewFlushMs;
                int previewFlushHr = FlushOne(reader, callback.Preview,
                                              options.FlushTimeoutMs,
                                              out previewFlushMs);
                callback.Preview.FlushHr = previewFlushHr;
                int h264Before = callback.H264.Samples;
                Thread.Sleep(options.H264TailMs);
                int h264After = callback.H264.Samples;
                result.H264SamplesAfterPreviewFlush = h264After - h264Before;

                if (callback.Preview.ErrorHr < 0)
                {
                    result.HResult = callback.Preview.ErrorHr;
                    result.Stage = "preview_capture";
                }
                else if (callback.H264.ErrorHr < 0)
                {
                    result.HResult = callback.H264.ErrorHr;
                    result.Stage = "h264_capture";
                }
                else if (previewFlushHr < 0)
                {
                    result.HResult = previewFlushHr;
                    result.Stage = "flush_preview";
                }
                else if (callback.H264.ErrorHr < 0)
                {
                    result.HResult = callback.H264.ErrorHr;
                    result.Stage = "h264_after_preview_flush";
                }
                else if (result.H264SamplesAfterPreviewFlush <= 0)
                {
                    result.HResult = EFail;
                    result.Stage = "h264_stalled_after_preview_flush";
                }
                else
                {
                    result.Status = "ok";
                    result.Stage = "complete";
                    result.HResult = 0;
                }
            }
        }
        catch (Exception exception)
        {
            result.HResult = ExceptionHResult(exception);
            result.Message = exception.Message;
        }
        finally
        {
            if (callback != null && reader != null)
            {
                if (callback.Preview != null &&
                    Volatile.Read(ref callback.Preview.FlushAttempted) == 0)
                {
                    double elapsed;
                    int hr = FlushOne(reader, callback.Preview,
                                      options.FlushTimeoutMs, out elapsed);
                    callback.Preview.FlushHr = hr;
                    if (hr < 0 && result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "flush_preview";
                        result.HResult = hr;
                    }
                }
                if (callback.H264 != null)
                {
                    double elapsed;
                    int hr = FlushOne(reader, callback.H264,
                                      options.FlushTimeoutMs, out elapsed);
                    callback.H264.FlushHr = hr;
                    if (hr < 0 && result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "flush_h264";
                        result.HResult = hr;
                    }
                }
                callback.Detach();
            }
            if (callback != null)
            {
                result.Preview = callback.Preview != null ?
                    callback.Preview.Snapshot() : result.Preview;
                result.H264 = callback.H264 != null ?
                    callback.H264.Snapshot() : result.H264;
            }
            Release(reader);
            if (source != null && sourceNeedsShutdown)
            {
                try
                {
                    int hr = source.Shutdown();
                    if (hr < 0 && result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "source_shutdown";
                        result.HResult = hr;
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
                    int hr = selected.ShutdownObject();
                    if (hr < 0 && result.HResult >= 0)
                    {
                        result.Status = "error";
                        result.Stage = "activation_shutdown";
                        result.HResult = hr;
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
            Release(previewChoice.MediaType);
            Release(h264Choice.MediaType);
            Release(source);
            Release(readerAttributes);
            Release(enumerationAttributes);
            if (devices != null)
                foreach (IMFActivate device in devices) Release(device);
            if (callback != null) callback.Dispose();
            GC.KeepAlive(callback);

            cycleWatch.Stop();
            result.ElapsedMs = cycleWatch.Elapsed.TotalMilliseconds;
        }
        return result;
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
                case '\n': builder.Append("\\n"); break;
                case '\r': builder.Append("\\r"); break;
                case '\t': builder.Append("\\t"); break;
                default: builder.Append(character); break;
            }
        }
        builder.Append('"');
        return builder.ToString();
    }

    private static string HexHResult(int hr)
    {
        return "0x" + unchecked((uint)hr).ToString("X8",
                                                   CultureInfo.InvariantCulture);
    }

    private static string StreamJson(StreamSnapshot stream)
    {
        return "{\"stream\":" + stream.Stream +
            ",\"hresult\":" + JsonString(HexHResult(stream.HResult)) +
            ",\"flush_hresult\":" + JsonString(HexHResult(stream.FlushHResult)) +
            ",\"flush_ms\":" + stream.FlushMs.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"samples\":" + stream.Samples +
            ",\"bytes\":" + stream.Bytes +
            ",\"first_frame_ms\":" +
            stream.FirstFrameMs.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"fps\":" + stream.Fps.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"timestamp_fps\":" +
            stream.TimestampFps.ToString("0.###", CultureInfo.InvariantCulture) + "}";
    }

    private static void PrintCycle(CycleResult result)
    {
        Console.WriteLine(
            "{\"event\":\"dual_cycle\",\"cycle\":" + result.Cycle +
            ",\"status\":" + JsonString(result.Status) +
            ",\"stage\":" + JsonString(result.Stage) +
            ",\"hresult\":" + JsonString(HexHResult(result.HResult)) +
            ",\"device\":" + JsonString(result.Device) +
            ",\"symbolic_link\":" + JsonString(result.SymbolicLink) +
            ",\"preview\":" + StreamJson(result.Preview) +
            ",\"h264\":" + StreamJson(result.H264) +
            ",\"h264_samples_after_preview_flush\":" +
            result.H264SamplesAfterPreviewFlush +
            ",\"elapsed_ms\":" +
            result.ElapsedMs.ToString("0.###", CultureInfo.InvariantCulture) +
            ",\"message\":" + JsonString(result.Message) + "}");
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
            Check(CoInitializeEx(IntPtr.Zero, CoInitMultithreaded));
            comInitialized = true;
            Check(MFExtern.MFStartup(MfVersion, MFStartup.Full));
            mfStarted = true;
            for (int cycle = 1; cycle <= options.Loops; ++cycle)
            {
                CycleResult result = RunCycle(options, cycle);
                PrintCycle(result);
                if (result.Status == "ok" && result.HResult >= 0) passed++;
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
            "{\"event\":\"dual_summary\",\"loops\":" + options.Loops +
            ",\"passed\":" + passed + ",\"failed\":" + failed +
            ",\"elapsed_ms\":" +
            runWatch.Elapsed.TotalMilliseconds.ToString("0.###",
                                                        CultureInfo.InvariantCulture) +
            "}");
        return failed == 0 ? 0 : 1;
    }
}
