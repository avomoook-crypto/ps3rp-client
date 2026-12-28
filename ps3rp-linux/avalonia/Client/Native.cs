using System.Runtime.InteropServices;
using System.Text;

using static Ps3Remote.UiText;

namespace Ps3Remote;

public static class Native
{
    public const string Library = "ps3rp_native";
    private const int DetailSize = 512;

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern int pr_find([MarshalAs(UnmanagedType.LPUTF8Str)] string host,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string mac, int port, byte[] address, byte[] consoleMac,
        byte[] detail, int capacity);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern nint pr_create();
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void pr_cancel(nint playback);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void pr_destroy(nint playback);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern int pr_open(nint playback, [MarshalAs(UnmanagedType.LPUTF8Str)] string host,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string consoleMac, int port,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string id, [MarshalAs(UnmanagedType.LPUTF8Str)] string key,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string deviceMac, [MarshalAs(UnmanagedType.LPUTF8Str)] string nickname,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string platform, [MarshalAs(UnmanagedType.LPUTF8Str)] string resolution,
        int bitrate, double delay, int audio, int reconnect, byte[] detail, int capacity);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int pr_picture(nint playback, out int width, out int height);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int pr_copy_picture(nint playback, nint output, int stride);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int pr_event(nint playback, double refresh, byte[] detail, int capacity);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void pr_input(nint playback, uint pressed,
        int lx, int ly, int rx, int ry, int home);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    public static extern void pr_audio(nint playback, [Out] short[] output, int length);

    public static string Text(byte[] utf8)
    {
        int length = Array.IndexOf(utf8, (byte)0);
        return Encoding.UTF8.GetString(utf8, 0, length >= 0 ? length : utf8.Length);
    }

    internal static PairingProfile Find(PairingProfile profile)
    {
        byte[] address = new byte[16], mac = new byte[18], detail = new byte[DetailSize];
        if (pr_find(profile.Host, profile.ConsoleMac, profile.Port, address, mac, detail, detail.Length) == 0)
            throw new InvalidOperationException(Detail(Text(detail)));
        return profile with { Host = Text(address), ConsoleMac = Text(mac) };
    }

    internal static string Open(nint playback, PairingProfile profile, StreamOptions options, bool reconnect,
                                CancellationToken cancel)
    {
        var detail = new byte[DetailSize];
        using var registration = cancel.Register(() => pr_cancel(playback));
        int success = pr_open(playback, profile.Host, profile.ConsoleMac, profile.Port, profile.DeviceId,
            profile.PairingKey, profile.DeviceMac, profile.Nickname, profile.Platform, options.Resolution,
            options.Bitrate, options.Delay, options.Audio ? 1 : 0, reconnect ? 1 : 0, detail, detail.Length);
        cancel.ThrowIfCancellationRequested();
        if (success == 0) throw new InvalidOperationException(Detail(Text(detail)));
        return Text(detail);
    }

    internal static string Detail(string detail) => detail switch
    {
        "console-no-answer" => T("ConsoleNoAnswer"),
        "invalid-pairing" => T("InvalidPairing"),
        "stream-refresh" => T("StreamRefresh"),
        "restore" => T("StreamRestore"),
        _ => detail
    };

    internal static string Error(Exception error) => error is DllNotFoundException or BadImageFormatException
        ? T("NativeUnavailable")
        : error.Message;
}

public interface IPlatformServices : IDisposable
{
    string DataDirectory { get; }
    ControllerState? PollController();
    IDisposable? StartAudio(nint playback);
}
