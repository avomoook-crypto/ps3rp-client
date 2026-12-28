using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.ApplicationLifetimes;
using Avalonia.Markup.Xaml;

namespace Ps3Remote;

public partial class App : Application
{
    public static IPlatformServices? PlatformServices { get; set; }
    public MainView? View { get; private set; }

    public override void Initialize() => AvaloniaXamlLoader.Load(this);

    public override void OnFrameworkInitializationCompleted()
    {
        View = new MainView(PlatformServices ?? throw new InvalidOperationException("Platform services missing."));
        if (ApplicationLifetime is IClassicDesktopStyleApplicationLifetime desktop)
        {
            var window = new Window
            {
                Title = "PS3 Remote Play", Width = 1024, Height = 720, MinWidth = 440, MinHeight = 460,
                Content = View, WindowStartupLocation = WindowStartupLocation.CenterScreen
            };
            window.Deactivated += (_, _) => View.SetForeground(false);
            window.Activated += (_, _) => View.SetForeground(true);
            window.Closing += async (_, args) =>
            {
                if (!View.IsPlaying) return;
                args.Cancel = true;
                await View.StopPlayback();
                window.Close();
            };
            desktop.MainWindow = window;
            desktop.Exit += (_, _) => PlatformServices?.Dispose();
        }
        else if (ApplicationLifetime is ISingleViewApplicationLifetime single)
            single.MainView = View;
        base.OnFrameworkInitializationCompleted();
    }
}
