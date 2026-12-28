using Avalonia;
using System.Runtime.InteropServices;

namespace Ps3Remote;

internal static class Program
{
    [STAThread]
    public static void Main(string[] args)
    {
        App.PlatformServices = new DesktopServices();
        AppBuilder.Configure<App>().UsePlatformDetect().StartWithClassicDesktopLifetime(args);
    }
}

internal sealed class DesktopServices : IPlatformServices
{
    private readonly byte[] _name = new byte[256];
    private readonly int[] _axes = new int[6];
    private bool _initialized;

    public string DataDirectory => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ps3rp");

    public ControllerState? PollController()
    {
        if (!_initialized)
        {
            if (pr_controller_start(_name, _name.Length) == 0)
                throw new InvalidOperationException(Native.Text(_name));
            _initialized = true;
        }

        int result = pr_controller_poll(out uint buttons, _axes, _name, _name.Length);
        if (result == 0) return null;
        ulong active;
        if (result == 1)
        {
            active = buttons & 0x1FFFFFu;
            if (_axes[4] > 16000) active |= ControllerState.Bit(GameButton.L2);
            if (_axes[5] > 16000) active |= ControllerState.Bit(GameButton.R2);
        }
        else
        {
            active = (ulong)buttons << (int)GameButton.Raw1;
            if ((_axes[4] & 1) != 0) active |= ControllerState.Bit(GameButton.Up);
            if ((_axes[4] & 2) != 0) active |= ControllerState.Bit(GameButton.Right);
            if ((_axes[4] & 4) != 0) active |= ControllerState.Bit(GameButton.Down);
            if ((_axes[4] & 8) != 0) active |= ControllerState.Bit(GameButton.Left);
        }
        return new ControllerState(Native.Text(_name), active, _axes[0] / 32768f,
            _axes[1] / 32768f, _axes[2] / 32768f, _axes[3] / 32768f);
    }

    public IDisposable? StartAudio(nint playback)
    {
        var detail = new byte[256];
        if (pr_desktop_audio(playback, detail, detail.Length) == 0)
            throw new InvalidOperationException(Native.Text(detail));
        // The native playback owns its SDL audio device.
        return null;
    }

    public void Dispose()
    {
        if (_initialized) pr_controller_stop();
    }

    [DllImport(Native.Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern int pr_controller_start(byte[] detail, int capacity);

    [DllImport(Native.Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern int pr_controller_poll(out uint buttons, [Out] int[] axes, byte[] name, int capacity);

    [DllImport(Native.Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern void pr_controller_stop();

    [DllImport(Native.Library, CallingConvention = CallingConvention.Cdecl)]
    private static extern int pr_desktop_audio(nint playback, byte[] detail, int capacity);
}
