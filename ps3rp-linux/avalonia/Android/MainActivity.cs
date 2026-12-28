using Android.App;
using Android.Content.PM;
using Android.OS;
using Android.Views;
using Avalonia.Android;

namespace Ps3Remote.Mobile;

[Activity(Label = "PS3 Remote Play", Theme = "@style/RemotePlayTheme", MainLauncher = true, Exported = true,
    ConfigurationChanges = ConfigChanges.Orientation | ConfigChanges.ScreenSize |
        ConfigChanges.KeyboardHidden | ConfigChanges.Keyboard | ConfigChanges.UiMode |
        ConfigChanges.ScreenLayout | ConfigChanges.SmallestScreenSize | ConfigChanges.Density)]
public sealed class MainActivity : AvaloniaMainActivity<App>
{
    private AndroidServices? _services;
    private MainView? RemoteView => (Avalonia.Application.Current as App)?.View;

    protected override void OnCreate(Bundle? savedInstanceState)
    {
        string directory = FilesDir?.AbsolutePath ?? throw new InvalidOperationException("App data unavailable.");
        _services = App.PlatformServices as AndroidServices ?? new AndroidServices(directory);
        App.PlatformServices = _services;
        base.OnCreate(savedInstanceState);
        Window?.AddFlags(WindowManagerFlags.KeepScreenOn);
    }

    public override bool DispatchKeyEvent(KeyEvent? e) =>
        e is not null && _services?.Dispatch(e) == true || base.DispatchKeyEvent(e);

    public override bool DispatchGenericMotionEvent(MotionEvent? e) =>
        e is not null && _services?.Dispatch(e) == true || base.DispatchGenericMotionEvent(e);

    public override void OnWindowFocusChanged(bool hasFocus)
    {
        if (!hasFocus) _services?.Clear();
        RemoteView?.SetForeground(hasFocus);
        base.OnWindowFocusChanged(hasFocus);
    }

    protected override void OnPause()
    {
        _services?.Clear();
        RemoteView?.SetForeground(false);
        base.OnPause();
    }

    protected override void OnDestroy()
    {
        _ = RemoteView?.StopPlayback();
        _services?.Dispose();
        base.OnDestroy();
    }
}

internal sealed class AndroidServices(string directory) : IPlatformServices
{
    private InputDevice? _device;
    private ulong _keys;
    private ulong _motionButtons;
    private float _lx, _ly, _rx, _ry;
    private long _nextScan;

    public string DataDirectory { get; } = directory;

    public ControllerState? PollController()
    {
        long now = System.Environment.TickCount64;
        if (now >= _nextScan)
        {
            _nextScan = now + 250;
            int[] ids = InputDevice.GetDeviceIds() ?? [];
            if (_device != null && !ids.Contains(_device.Id))
            {
                _device = null;
                Clear();
            }
            if (_device == null)
            {
                foreach (int id in ids)
                {
                    var device = InputDevice.GetDevice(id);
                    if (IsGamepad(device))
                    {
                        _device = device;
                        break;
                    }
                }
            }
        }
        return _device == null ? null : new ControllerState(_device.Name ?? "HID", _keys | _motionButtons, _lx, _ly, _rx, _ry);
    }

    private static bool IsGamepad(InputDevice? device) =>
        device != null && (HasSource(device.Sources, InputSourceType.Gamepad) ||
                           HasSource(device.Sources, InputSourceType.Joystick));

    private static bool HasSource(InputSourceType sources, InputSourceType source) => (sources & source) == source;

    public bool Dispatch(KeyEvent e)
    {
        if (!IsGamepad(e.Device) ||
            !(HasSource(e.Source, InputSourceType.Gamepad) || HasSource(e.Source, InputSourceType.Dpad) ||
              HasSource(e.Source, InputSourceType.Joystick)) ||
            e.Action is not (KeyEventActions.Down or KeyEventActions.Up)) return false;
        var button = e.KeyCode switch
        {
            Keycode.ButtonA => GameButton.South, Keycode.ButtonB => GameButton.East,
            Keycode.ButtonX => GameButton.West, Keycode.ButtonY => GameButton.North,
            Keycode.ButtonL1 => GameButton.L1, Keycode.ButtonR1 => GameButton.R1,
            Keycode.ButtonL2 => GameButton.L2, Keycode.ButtonR2 => GameButton.R2,
            Keycode.ButtonThumbl => GameButton.LeftStick, Keycode.ButtonThumbr => GameButton.RightStick,
            Keycode.ButtonSelect => GameButton.Select, Keycode.ButtonStart => GameButton.Start, Keycode.ButtonMode => GameButton.Guide,
            Keycode.DpadUp => GameButton.Up, Keycode.DpadDown => GameButton.Down,
            Keycode.DpadLeft => GameButton.Left, Keycode.DpadRight => GameButton.Right,
            Keycode.ButtonC => GameButton.Misc, Keycode.ButtonZ => GameButton.Touchpad,
            >= Keycode.Button1 and <= Keycode.Button16 => (GameButton)((int)GameButton.Raw1 + (int)e.KeyCode - (int)Keycode.Button1),
            _ => (GameButton?)null
        };
        if (button == null) return false;
        if (e.Action == KeyEventActions.Down) Select(e.Device!);
        if (_device?.Id != e.DeviceId) return true;
        ulong bit = ControllerState.Bit(button.Value);
        if (e.Action == KeyEventActions.Down) _keys |= bit;
        else _keys &= ~bit;
        return true;
    }

    public bool Dispatch(MotionEvent e)
    {
        var device = e.Device;
        if (!IsGamepad(device) || !HasSource(e.Source, InputSourceType.Joystick) || e.ActionMasked != MotionEventActions.Move)
            return false;

        float Read(Axis axis, float fallback = 0)
        {
            var range = device!.GetMotionRange(axis, e.Source);
            if (range == null) return fallback;
            float value = e.GetAxisValue(axis);
            return Math.Abs(value) <= range.Flat ? 0 : value;
        }

        float lx = Read(Axis.X), ly = Read(Axis.Y);
        bool hasZPair = device!.GetMotionRange(Axis.Z, e.Source) != null &&
                        device.GetMotionRange(Axis.Rz, e.Source) != null;
        float rx = hasZPair ? Read(Axis.Z) : Read(Axis.Rx);
        float ry = hasZPair ? Read(Axis.Rz) : Read(Axis.Ry);

        ulong buttons = 0;
        void Button(GameButton button, bool down)
        {
            if (down) buttons |= ControllerState.Bit(button);
        }

        float hatX = Read(Axis.HatX), hatY = Read(Axis.HatY);
        Button(GameButton.Left, hatX < -0.5f);
        Button(GameButton.Right, hatX > 0.5f);
        Button(GameButton.Up, hatY < -0.5f);
        Button(GameButton.Down, hatY > 0.5f);
        Button(GameButton.L2, Math.Max(Read(Axis.Ltrigger), Read(Axis.Brake)) > 0.45f);
        Button(GameButton.R2, Math.Max(Read(Axis.Rtrigger), Read(Axis.Gas)) > 0.45f);

        if (buttons != 0 || Math.Max(Math.Max(Math.Abs(lx), Math.Abs(ly)), Math.Max(Math.Abs(rx), Math.Abs(ry))) > 0.25f)
            Select(device);
        if (_device?.Id == device.Id)
        {
            (_lx, _ly, _rx, _ry) = (lx, ly, rx, ry);
            _motionButtons = buttons;
        }
        return true;
    }

    private void Select(InputDevice device)
    {
        if (_device?.Id == device.Id) return;
        Clear();
        _device = device;
    }

    public void Clear()
    {
        (_lx, _ly, _rx, _ry) = (0, 0, 0, 0);
        _keys = _motionButtons = 0;
    }

    public IDisposable StartAudio(nint playback) => new AndroidAudio(playback);
    public void Dispose() => Clear();
}
