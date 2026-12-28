using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Platform.Storage;
using Avalonia.Threading;

using static Ps3Remote.UiText;

namespace Ps3Remote;

public sealed class MainView : UserControl
{
    private static readonly IBrush Panel = Brush.Parse("#20232B");
    private static readonly IBrush BorderColor = Brush.Parse("#373C48");
    private static readonly IBrush Secondary = Brush.Parse("#B4BBC9");
    private static readonly IBrush Accent = Brush.Parse("#F7BA73");
    private readonly IPlatformServices _platform;
    private readonly PreferenceStore _store;
    private readonly Preferences _settings;
    private readonly Player _player;
    private readonly ContentControl _content = new();
    private readonly TextBlock _status = Text("", 14, Secondary);
    private readonly TextBlock _controllerStatus = Text("", 13, Secondary);
    private readonly Button _home = Button("");
    private readonly Button _settingsTab = Button("");
    private readonly Button _inputTab = Button("");
    private readonly Border _screen = new()
    {
        Background = Brush.Parse("#0B0D11"), CornerRadius = new CornerRadius(12), ClipToBounds = true
    };
    private readonly Image _video = new() { Stretch = Stretch.Uniform };
    private Page _page;
    private bool _foreground = true;
    private Exception? _controllerError;
    private Task? _playing;
    private ulong _lastButtons;
    private ControllerState? _lastController;
    private PsButton? _capture;
    private bool _captureGamepad;
    private TextBlock? _mappingStatus;

    private enum Page { Home, Settings, Input, Wizard }

    public MainView(IPlatformServices platform)
    {
        _platform = platform;
        _store = new PreferenceStore(platform.DataDirectory);
        try { _settings = _store.Load(); }
        catch (Exception error)
        {
            _settings = new Preferences();
            UiText.UseLanguage(_settings.Language);
            _status.Text = T("SettingsLoadError", error.Message);
        }
        ApplyLanguage();

        _player = new Player(platform);
        _player.Frame += frame =>
        {
            _video.Source = frame;
            _video.InvalidateVisual();
            _video.IsVisible = frame != null;
            if (frame != null) _screen.Child = _video;
            else if (_page == Page.Home && _player.Active)
                _screen.Child = Placeholder(T("WaitingForVideo"), T("WaitingForVideoHint"));
        };
        _player.Status += line => _status.Text = line;
        _player.ActivityChanged += () =>
        {
            if (_page == Page.Home) ShowHome();
            UpdateNavigation();
        };

        _home.Click += (_, _) => Show(Page.Home);
        _settingsTab.Click += (_, _) => Show(Page.Settings);
        _inputTab.Click += (_, _) => Show(Page.Input);
        var identity = Text("PS3 Remote Play", 21);
        identity.FontWeight = FontWeight.Bold;
        identity.Foreground = Accent;
        var header = new StackPanel { Spacing = 10, Children = { identity, Actions(_home, _settingsTab, _inputTab) } };
        var footer = new StackPanel { Spacing = 4, Children = { _status, _controllerStatus } };
        var layout = new Grid { RowDefinitions = new RowDefinitions("Auto,*,Auto"), RowSpacing = 16, Margin = new Thickness(20) };
        layout.Children.Add(header);
        Grid.SetRow(_content, 1);
        layout.Children.Add(_content);
        Grid.SetRow(footer, 2);
        layout.Children.Add(footer);
        Content = layout;
        Focusable = true;
        AddHandler(KeyDownEvent, OnKeyDown, RoutingStrategies.Tunnel);
        AddHandler(KeyUpEvent, OnKeyUp, RoutingStrategies.Tunnel, handledEventsToo: true);

        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(16) };
        timer.Tick += (_, _) => Tick();
        AttachedToVisualTree += (_, _) => timer.Start();
        DetachedFromVisualTree += (_, _) => timer.Stop();
        Show(Page.Home);
    }

    public bool IsPlaying => _player.Active;

    public async Task StopPlayback()
    {
        _player.Stop();
        if (_playing != null) await _playing;
    }

    public void SetForeground(bool foreground)
    {
        _foreground = foreground;
        if (!foreground)
        {
            _lastController = null;
            _player.ClearKeys();
        }
        if (!foreground && _player.Connected) _player.Tick(_settings, null);
    }

    private void Show(Page page)
    {
        if (_player.Active && page != Page.Home) return;
        _capture = null;
        _mappingStatus = null;
        _page = page;
        switch (page)
        {
            case Page.Home: ShowHome(); break;
            case Page.Settings: ShowSettings(); break;
            case Page.Input: ShowInput(); break;
            case Page.Wizard: ShowWizardImport(); break;
        }
        UpdateNavigation();
    }

    private void UpdateNavigation()
    {
        _home.Classes.Set("selected", _page == Page.Home);
        _settingsTab.Classes.Set("selected", _page is Page.Settings or Page.Wizard);
        _inputTab.Classes.Set("selected", _page == Page.Input);
        _settingsTab.IsEnabled = _inputTab.IsEnabled = !_player.Active;
    }

    private void ApplyLanguage()
    {
        UiText.UseLanguage(_settings.Language);
        _home.Content = Text(T("Play"), 14);
        _settingsTab.Content = Text(T("Settings"), 14);
        _inputTab.Content = Text(T("Input"), 14);
        if (_controllerError is { } error)
            _controllerStatus.Text = T("GamepadError", Native.Error(error));
    }

    private void ShowHome()
    {
        var profile = _settings.Console;
        string destination = profile == null ? T("AddConsole") :
            profile.Host.Length == 0 ? T("LocalConsole") : $"PlayStation 3 · {profile.Host}";
        var title = Text(destination, 23);
        title.FontWeight = FontWeight.SemiBold;
        var start = Button(_player.Active ? T("Disconnect") : profile == null ? T("SetUpConnection") : T("Connect"), true);
        start.Click += async (_, _) =>
        {
            if (_player.Active)
            {
                start.IsEnabled = false;
                await StopPlayback();
            }
            else if (profile == null) Show(Page.Wizard);
            else
            {
                _playing = _player.Play(profile, _settings.Stream);
                Focus();
                await _playing;
            }
        };

        var actions = Actions(start);
        if (TopLevel.GetTopLevel(this) is Window window && (_player.Active || window.WindowState == WindowState.FullScreen))
        {
            var fullscreen = Button(window.WindowState == WindowState.FullScreen ? T("LeaveFullScreen") : T("FullScreen"));
            fullscreen.Click += (_, _) =>
            {
                window.WindowState = window.WindowState == WindowState.FullScreen ? WindowState.Normal : WindowState.FullScreen;
                fullscreen.Content = Text(window.WindowState == WindowState.FullScreen ? T("LeaveFullScreen") : T("FullScreen"), 14);
                Focus();
            };
            actions.Children.Add(fullscreen);
        }

        var bar = new StackPanel { Spacing = 9, Children = { title, actions } };
        var layout = new Grid { RowDefinitions = new RowDefinitions("*,Auto"), RowSpacing = 16 };
        _screen.Child = _video.Source != null ? _video :
            _player.Active ? Placeholder(T("WaitingForVideo"), T("WaitingForVideoHint")) :
            Placeholder(T("RemotePlay"), profile == null
                ? T("ImportAndDiscover")
                : T("StartRemotePlay"));
        if (_screen.Parent is Grid previous) previous.Children.Remove(_screen);
        layout.Children.Add(_screen);
        Grid.SetRow(bar, 1);
        layout.Children.Add(bar);
        _content.Content = layout;
    }

    private static Control Placeholder(string title, string description)
    {
        var heading = Text(title, 22);
        heading.TextAlignment = TextAlignment.Center;
        heading.FontWeight = FontWeight.SemiBold;
        var body = Text(description, 15, Secondary);
        body.TextAlignment = TextAlignment.Center;
        return new StackPanel
        {
            HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(22), MaxWidth = 480, Spacing = 9, Children = { heading, body }
        };
    }

    private void ShowSettings()
    {
        var stream = _settings.Stream;
        var language = new ComboBox
        {
            ItemsSource = new[] { T("SystemLanguage"), "English", "Русский" },
            SelectedIndex = (int)_settings.Language
        };
        var resolution = new ComboBox { ItemsSource = StreamOptions.Resolutions, SelectedItem = stream.Resolution };
        var bitrate = Number(stream.Bitrate, 0, 1024000, 16000);
        var deadZone = Number((decimal)(stream.DeadZone * 100), 0, 50, 1);
        var delay = Number((decimal)stream.Delay, 0, 10, 0.5m);
        var refresh = Number((decimal)stream.Refresh, 0, 3600, 1);
        var audio = new CheckBox { Content = T("EnableAudio"), IsChecked = stream.Audio };
        var save = Button(T("Save"), true);
        save.Click += (_, _) =>
        {
            if (resolution.SelectedItem is not string selected || bitrate.Value == null || deadZone.Value == null ||
                delay.Value == null || refresh.Value == null)
            {
                _status.Text = T("StreamFieldsRequired");
                return;
            }
            var previous = _settings.Stream;
            var previousLanguage = _settings.Language;
            _settings.Language = language.SelectedIndex < 0 ? previousLanguage : (UiLanguage)language.SelectedIndex;
            _settings.Stream = new StreamOptions(selected, (int)bitrate.Value, audio.IsChecked == true,
                (double)deadZone.Value / 100, (double)delay.Value, (double)refresh.Value);
            if (Save())
            {
                if (previousLanguage != _settings.Language)
                {
                    ApplyLanguage();
                    ShowSettings();
                }
                _status.Text = T("SettingsSaved");
            }
            else
            {
                _settings.Stream = previous;
                _settings.Language = previousLanguage;
            }
        };
        var wizard = Button(T("OpenWizard"));
        wizard.Click += (_, _) => Show(Page.Wizard);
        Present(T("Settings"),
            Card(T("Appearance"), Field(T("Language"), language)),
            Card(T("Connection"), Text(_settings.Console is { } profile
                ? T("ProfileLoaded", profile.Port) : T("NoProfile"), 15, Secondary),
                Actions(wizard)),
            Card(T("Stream"), Field(T("Resolution"), resolution), Field(T("Bitrate"), bitrate),
                Field(T("StartupDelay"), delay), Field(T("Refresh"), refresh),
                audio, Field(T("DeadZone"), deadZone), Actions(save)));
    }

    private void ShowWizardImport()
    {
        var load = Button(T("ChooseFile"), true);
        load.Click += async (_, _) =>
        {
            var storage = TopLevel.GetTopLevel(this)?.StorageProvider;
            if (storage == null || !storage.CanOpen)
            {
                _status.Text = T("FilePickerUnavailable");
                return;
            }
            load.IsEnabled = false;
            try
            {
                var files = await storage.OpenFilePickerAsync(new FilePickerOpenOptions { Title = T("PickerTitle"), AllowMultiple = false });
                if (files.Count == 0 || _page != Page.Wizard) return;
                await using var file = await files[0].OpenReadAsync();
                byte[] buffer = new byte[64 * 1024 + 1];
                int length = await file.ReadAtLeastAsync(buffer, buffer.Length, false);
                if (length == buffer.Length) throw new FormatException(T("ProfileTooLarge"));
                var (profile, stream) = PairingProfile.Import(System.Text.Encoding.UTF8.GetString(buffer, 0, length).TrimStart('\uFEFF'));
                if (_page == Page.Wizard) ShowWizardAddress(profile, stream);
            }
            catch (Exception error) { _status.Text = T("ImportFailed", error.Message); }
            finally { load.IsEnabled = true; }
        };
        var actions = Actions(load);
        if (_settings.Console is { } existing)
        {
            var useCurrent = Button(T("UseProfile"));
            useCurrent.Click += (_, _) => ShowWizardAddress(existing, null);
            actions.Children.Add(useCurrent);
        }
        Present(T("Wizard"),
            Card(T("WizardProfile"),
                Text(T("WizardProfileHint"), 15, Secondary),
                actions));
    }

    private void ShowWizardAddress(PairingProfile profile, StreamOptions? importedStream)
    {
        var host = new TextBox { Text = profile.Host, Watermark = T("AddressExample"), MaxLength = 15 };
        var port = Number(profile.Port, 1, 65535, 1);
        var find = Button(T("FindConsole"));
        var save = Button(T("SaveProfile"), true);
        var back = Button(T("Back"));
        var result = Text("", 14, Secondary);
        back.Click += (_, _) => ShowWizardImport();

        PairingProfile? Selected()
        {
            string address = host.Text?.Trim() ?? "";
            if (address.Length > 0 && !PairingProfile.IsAddress(address))
            {
                result.Text = T("InvalidAddress");
                return null;
            }
            if (port.Value == null)
            {
                result.Text = T("InvalidPort");
                return null;
            }
            return profile with { Host = address, Port = (int)port.Value };
        }

        find.Click += async (_, _) =>
        {
            if (Selected() is not { } current) return;
            result.Text = T("FindingConsole");
            host.IsEnabled = port.IsEnabled = find.IsEnabled = save.IsEnabled = false;
            try
            {
                profile = await Task.Run(() => Native.Find(current));
                host.Text = profile.Host;
                result.Text = T("ConsoleFound", profile.Host);
            }
            catch (Exception error) { result.Text = Native.Error(error); }
            finally { host.IsEnabled = port.IsEnabled = find.IsEnabled = save.IsEnabled = true; }
        };
        save.Click += (_, _) =>
        {
            if (Selected() is not { } current) return;
            var previous = _settings.Console;
            var previousStream = _settings.Stream;
            _settings.Console = current;
            if (importedStream != null) _settings.Stream = importedStream with { Audio = previousStream.Audio, DeadZone = previousStream.DeadZone };
            if (Save())
            {
                _status.Text = T("ProfileSaved");
                Show(Page.Home);
            }
            else
            {
                _settings.Console = previous;
                _settings.Stream = previousStream;
            }
        };
        Present(T("Wizard"),
            Card(T("WizardAddress"), Text(T("WizardAddressHint"), 15, Secondary),
                Field(T("Address"), host), Field(T("Port"), port), result, Actions(back, find, save)));
    }

    private void ShowInput()
    {
        _mappingStatus = Text(T("BindingHint"), 14, Secondary);
        var cancel = Button(T("CancelBinding"));
        cancel.Click += (_, _) => ClearCapture();
        var reset = Button(T("ResetBindings"));
        reset.Click += (_, _) =>
        {
            ClearCapture();
            var keys = _settings.Keys;
            var pad = _settings.Gamepad;
            _settings.Keys = InputBindings.DefaultKeys();
            _settings.Gamepad = InputBindings.DefaultGamepad();
            if (Save()) ShowInput();
            else
            {
                _settings.Keys = keys;
                _settings.Gamepad = pad;
            }
        };

        var rows = new StackPanel { Spacing = 5 };
        foreach (var action in Enum.GetValues<PsButton>())
        {
            var keys = _settings.Keys.Where(binding => binding.Value == action).Select(binding => InputBindings.Label(binding.Key));
            var buttons = _settings.Gamepad.Where(binding => binding.Value == action).Select(binding => InputBindings.Label(binding.Key));
            var key = MappingButton(keys, action, false);
            var pad = MappingButton(buttons, action, true);
            var row = new Grid { ColumnDefinitions = new ColumnDefinitions("58,*,*"), ColumnSpacing = 6 };
            var label = Text(InputBindings.Label(action), 15);
            label.VerticalAlignment = VerticalAlignment.Center;
            row.Children.Add(label);
            Grid.SetColumn(key, 1);
            row.Children.Add(key);
            Grid.SetColumn(pad, 2);
            row.Children.Add(pad);
            rows.Children.Add(row);
        }
        var columns = new Grid { ColumnDefinitions = new ColumnDefinitions("58,*,*"), ColumnSpacing = 6 };
        var keyboard = Text(T("Keyboard"), 14, Secondary);
        var gamepad = Text(T("Gamepad"), 14, Secondary);
        Grid.SetColumn(keyboard, 1);
        columns.Children.Add(keyboard);
        Grid.SetColumn(gamepad, 2);
        columns.Children.Add(gamepad);
        Present(T("Input"), Card(T("Bindings"), _mappingStatus, Actions(cancel, reset), columns, rows));
    }

    private Button MappingButton(IEnumerable<string> values, PsButton action, bool gamepad)
    {
        var label = string.Join(" / ", values);
        var button = Button(label.Length > 0 ? label : T("Bind"));
        button.HorizontalAlignment = HorizontalAlignment.Stretch;
        button.HorizontalContentAlignment = HorizontalAlignment.Center;
        button.Click += (_, _) =>
        {
            _capture = action;
            _captureGamepad = gamepad;
            _mappingStatus!.Text = T(gamepad ? "CaptureGamepad" : "CaptureKey", InputBindings.Label(action));
            if (!gamepad) Focus();
        };
        var clear = new MenuItem { Header = T("RemoveBinding"), IsEnabled = label.Length > 0 };
        clear.Click += (_, _) =>
        {
            ClearCapture();
            if (gamepad) Assign(_settings.Gamepad, (GameButton?)null, action);
            else Assign(_settings.Keys, (PhysicalKey?)null, action);
        };
        button.ContextMenu = new ContextMenu { ItemsSource = new[] { clear } };
        return button;
    }

    private void Assign<T>(Dictionary<T, PsButton> map, T? source, PsButton action) where T : struct, Enum
    {
        var previous = new Dictionary<T, PsButton>(map);
        foreach (var input in map.Where(binding => binding.Value == action).Select(binding => binding.Key).ToArray())
            map.Remove(input);
        if (source is T inputSource) map[inputSource] = action;
        ClearCapture();
        if (Save()) ShowInput();
        else
        {
            map.Clear();
            foreach (var binding in previous) map.Add(binding.Key, binding.Value);
        }
    }

    private void ClearCapture()
    {
        _capture = null;
        if (_mappingStatus != null) _mappingStatus.Text = T("BindingHint");
    }

    private void OnKeyDown(object? sender, KeyEventArgs e)
    {
        var key = InputBindings.KeyboardInput(e);
        if (_capture is { } action && !_captureGamepad)
        {
            if (key != PhysicalKey.None) Assign(_settings.Keys, key, action);
            e.Handled = true;
        }
        else if (_foreground && _player.Connected && _settings.Keys.ContainsKey(key))
        {
            _player.Key(key, true, _settings, _lastController);
            e.Handled = true;
        }
    }

    private void OnKeyUp(object? sender, KeyEventArgs e)
    {
        var key = InputBindings.KeyboardInput(e);
        _player.Key(key, false, _settings, _foreground ? _lastController : null);
        if (_player.Connected && _settings.Keys.ContainsKey(key)) e.Handled = true;
    }

    private void Tick()
    {
        ControllerState? controller = null;
        if (_controllerError == null)
        {
            try { controller = _platform.PollController(); }
            catch (Exception error)
            {
                _controllerError = error;
                _controllerStatus.Text = T("GamepadError", Native.Error(error));
            }
            if (_controllerError == null)
            {
                string label = controller is { } pad ? T("GamepadConnected", pad.Name) : T("GamepadDisconnected");
                if (_controllerStatus.Text != label) _controllerStatus.Text = label;
            }
        }
        ulong buttons = controller?.Buttons ?? 0;
        ulong pressed = buttons & ~_lastButtons;
        _lastButtons = buttons;
        if (_foreground && _capture is { } action && _captureGamepad && pressed != 0)
            Assign(_settings.Gamepad, (GameButton)System.Numerics.BitOperations.TrailingZeroCount(pressed), action);
        _lastController = _foreground ? controller : null;
        _player.Tick(_settings, _lastController);
    }

    private bool Save()
    {
        try { _store.Save(_settings); return true; }
        catch (Exception error) { _status.Text = T("SettingsSaveError", error.Message); return false; }
    }

    private void Present(string heading, params Control[] sections)
    {
        var title = Text(heading, 26);
        title.FontWeight = FontWeight.SemiBold;
        var body = new StackPanel { Spacing = 14, MaxWidth = 720, HorizontalAlignment = HorizontalAlignment.Stretch };
        body.Children.Add(title);
        foreach (var section in sections) body.Children.Add(section);
        _content.Content = new ScrollViewer { Content = body, HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled };
    }

    private static Control Card(string heading, params Control[] content)
    {
        var title = Text(heading, 18);
        title.FontWeight = FontWeight.SemiBold;
        var panel = new StackPanel { Spacing = 12 };
        panel.Children.Add(title);
        foreach (var control in content) panel.Children.Add(control);
        return new Border { Background = Panel, BorderBrush = BorderColor, BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(12), Padding = new Thickness(16), Child = panel };
    }

    private static Control Field(string name, Control control) =>
        new StackPanel { Spacing = 5, Children = { Text(name, 14, Secondary), control } };

    private static TextBlock Text(string text, double size, IBrush? color = null)
    {
        var label = new TextBlock { Text = text, FontSize = size, TextWrapping = TextWrapping.Wrap };
        if (color != null) label.Foreground = color;
        return label;
    }

    private static Button Button(string label, bool primary = false)
    {
        var button = new Button { Content = Text(label, 14) };
        if (primary) button.Classes.Add("primary");
        return button;
    }

    private static WrapPanel Actions(params Control[] controls)
    {
        var panel = new WrapPanel { Orientation = Orientation.Horizontal };
        foreach (var control in controls)
        {
            control.Margin = new Thickness(0, 0, 8, 4);
            panel.Children.Add(control);
        }
        return panel;
    }

    private static NumericUpDown Number(decimal value, decimal min, decimal max, decimal increment) =>
        new() { Value = value, Minimum = min, Maximum = max, Increment = increment, ClipValueToMinMax = true };
}
