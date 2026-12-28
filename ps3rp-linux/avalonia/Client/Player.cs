using Avalonia;
using Avalonia.Input;
using Avalonia.Media.Imaging;
using Avalonia.Platform;

using static Ps3Remote.UiText;

namespace Ps3Remote;

internal sealed class Player(IPlatformServices platform)
{
    public event Action<WriteableBitmap?>? Frame;
    public event Action<string>? Status;
    public event Action? ActivityChanged;

    private readonly byte[] _detail = new byte[512];
    private readonly HashSet<PhysicalKey> _keys = [];
    private CancellationTokenSource? _cancel;
    private TaskCompletionSource<(int Code, string Detail)>? _end;
    private nint _playback;
    private WriteableBitmap? _bitmap;
    private uint _pressed;
    private (int X, int Y, int RX, int RY) _axes = (128, 128, 128, 128);
    private bool _warning;

    public bool Active => _cancel != null;
    public bool Connected => _playback != 0;
    public void Key(PhysicalKey key, bool down, Preferences preferences, ControllerState? controller)
    {
        bool changed = down ? _keys.Add(key) : _keys.Remove(key);
        if (changed && Connected) SendInput(preferences, controller);
    }

    public void ClearKeys() => _keys.Clear();

    public void Stop()
    {
        if (_cancel == null || _cancel.IsCancellationRequested) return;
        Status?.Invoke(T("Disconnecting"));
        _cancel.Cancel();
    }

    public async Task Play(PairingProfile profile, StreamOptions options)
    {
        if (Active) return;
        using var cancel = new CancellationTokenSource();
        _cancel = cancel;
        ActivityChanged?.Invoke();
        int retries = 0;
        bool reconnect = false;
        try
        {
            while (!cancel.IsCancellationRequested)
            {
                nint playback = 0;
                IDisposable? audio = null;
                bool hasVideo = false;
                string failure;
                try
                {
                    Status?.Invoke(reconnect ? T("Reconnecting", retries) : T("Connecting"));
                    playback = Native.pr_create();
                    if (playback == 0) throw new OutOfMemoryException();
                    string console = await Task.Run(() => Native.Open(playback, profile, options, reconnect, cancel.Token));
                    cancel.Token.ThrowIfCancellationRequested();
                    string audioError = "";
                    if (options.Audio)
                    {
                        try { audio = platform.StartAudio(playback); }
                        catch (Exception error) { audioError = " · " + T("AudioError", Native.Error(error)); }
                    }
                    _pressed = 0;
                    _axes = (128, 128, 128, 128);
                    _warning = false;
                    _end = new(TaskCreationOptions.RunContinuationsAsynchronously);
                    _playback = playback;
                    ActivityChanged?.Invoke();
                    Status?.Invoke(console + audioError);
                    var result = await _end.Task.WaitAsync(cancel.Token);
                    hasVideo = _bitmap != null;
                    failure = result.Detail;
                    if (result.Code == 2)
                    {
                        Status?.Invoke(T("ConsoleEnded"));
                        return;
                    }
                }
                catch (Exception error) when (!cancel.IsCancellationRequested)
                {
                    failure = Native.Error(error);
                    if (!reconnect)
                    {
                        Status?.Invoke(failure);
                        return;
                    }
                }
                finally
                {
                    _playback = 0;
                    _end = null;
                    ClearKeys();
                    Frame?.Invoke(null);
                    _bitmap?.Dispose();
                    _bitmap = null;
                    ActivityChanged?.Invoke();
                    if (playback != 0)
                    {
                        try { audio?.Dispose(); }
                        finally { await Task.Run(() => Native.pr_destroy(playback)); }
                    }
                }

                retries = hasVideo ? 1 : retries + 1;
                if (retries > 3)
                {
                    Status?.Invoke(T("ConnectionLost", failure));
                    return;
                }
                reconnect = true;
                await Task.Delay(500, cancel.Token);
            }
        }
        catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
        finally
        {
            _cancel = null;
            if (cancel.IsCancellationRequested) Status?.Invoke(T("SessionEnded"));
            ActivityChanged?.Invoke();
        }
    }

    public void Tick(Preferences preferences, ControllerState? controller)
    {
        if (_playback == 0 || _end == null || _end.Task.IsCompleted) return;
        try
        {
            SendInput(preferences, controller);
            if (Native.pr_picture(_playback, out int width, out int height) != 0 && width > 0 && height > 0)
            {
                var size = new PixelSize(width, height);
                var bitmap = _bitmap;
                if (bitmap == null || bitmap.PixelSize != size)
                    bitmap = new WriteableBitmap(size, new Vector(96, 96), PixelFormat.Bgra8888, AlphaFormat.Opaque);
                bool copied;
                using (var buffer = bitmap.Lock())
                    copied = Native.pr_copy_picture(_playback, buffer.Address, buffer.RowBytes) != 0;
                if (!copied)
                {
                    if (bitmap != _bitmap) bitmap.Dispose();
                    throw new InvalidOperationException(T("FrameError"));
                }
                var previous = _bitmap;
                _bitmap = bitmap;
                Frame?.Invoke(bitmap);
                if (previous != bitmap) previous?.Dispose();
            }
            int code = Native.pr_event(_playback, preferences.Stream.Refresh, _detail, _detail.Length);
            if (code is 1 or 2) _end.TrySetResult((code, Native.Detail(Native.Text(_detail))));
            else if (code == 3 && !_warning)
            {
                _warning = true;
                Status?.Invoke(T("ControlsLost", Native.Detail(Native.Text(_detail))));
            }
            else if (code == 0) _warning = false;
        }
        catch (Exception error)
        {
            _end.TrySetResult((1, Native.Error(error)));
        }
    }

    private void SendInput(Preferences preferences, ControllerState? controller)
    {
        uint pressed = 0;
        foreach (var key in _keys)
            if (preferences.Keys.TryGetValue(key, out var action)) pressed |= 1u << (int)action;

        var axes = (128, 128, 128, 128);
        if (controller is { } pad)
        {
            foreach (var binding in preferences.Gamepad)
                if (pad.Has(binding.Key)) pressed |= 1u << (int)binding.Value;
            if (pad.Has(GameButton.Start) && pad.Has(GameButton.Select) &&
                preferences.Gamepad.TryGetValue(GameButton.Start, out var start) && start == PsButton.Start &&
                preferences.Gamepad.TryGetValue(GameButton.Select, out var select) && select == PsButton.Select)
                pressed |= 1u << (int)PsButton.Home;
            var deadZone = preferences.Stream.DeadZone;
            axes = (InputBindings.Axis(pad.LX, deadZone), InputBindings.Axis(pad.LY, deadZone),
                InputBindings.Axis(pad.RX, deadZone), InputBindings.Axis(pad.RY, deadZone));
        }
        uint changed = pressed ^ _pressed;
        uint homeBit = 1u << (int)PsButton.Home;
        if (changed != 0 || axes != _axes)
            Native.pr_input(_playback, pressed, axes.Item1, axes.Item2, axes.Item3, axes.Item4,
                (changed & pressed & homeBit) != 0 ? 1 : 0);
        _pressed = pressed;
        _axes = axes;
    }
}
