using Avalonia.Input;

namespace Ps3Remote;

// The first 16 positions match the buttons exposed by the native bridge.
public enum PsButton
{
    Up, Down, Left, Right, Cross, Circle, Square, Triangle, L1, R1, L2, R2, L3, R3, Select, Start, Home
}

public enum GameButton
{
    South, East, West, North, Select, Guide, Start, LeftStick, RightStick,
    L1, R1, Up, Down, Left, Right, Misc, Paddle1, Paddle2, Paddle3, Paddle4, Touchpad,
    L2, R2,
    Raw1 = 32, Raw2, Raw3, Raw4, Raw5, Raw6, Raw7, Raw8,
    Raw9, Raw10, Raw11, Raw12, Raw13, Raw14, Raw15, Raw16,
    Raw17, Raw18, Raw19, Raw20, Raw21, Raw22, Raw23, Raw24,
    Raw25, Raw26, Raw27, Raw28, Raw29, Raw30, Raw31, Raw32
}

public readonly record struct ControllerState(string Name, ulong Buttons, float LX, float LY, float RX, float RY)
{
    public bool Has(GameButton button) => (Buttons & Bit(button)) != 0;
    public static ulong Bit(GameButton button) => 1UL << (int)button;
}

internal static class InputBindings
{
    public static Dictionary<PhysicalKey, PsButton> DefaultKeys() => new()
    {
        [PhysicalKey.ArrowUp] = PsButton.Up, [PhysicalKey.ArrowDown] = PsButton.Down, [PhysicalKey.ArrowLeft] = PsButton.Left, [PhysicalKey.ArrowRight] = PsButton.Right,
        [PhysicalKey.Z] = PsButton.Cross, [PhysicalKey.X] = PsButton.Circle, [PhysicalKey.A] = PsButton.Square, [PhysicalKey.S] = PsButton.Triangle,
        [PhysicalKey.Q] = PsButton.L1, [PhysicalKey.W] = PsButton.R1, [PhysicalKey.Digit1] = PsButton.L2, [PhysicalKey.Digit2] = PsButton.R2,
        [PhysicalKey.E] = PsButton.L3, [PhysicalKey.R] = PsButton.R3, [PhysicalKey.Enter] = PsButton.Start,
        [PhysicalKey.Backspace] = PsButton.Select, [PhysicalKey.ShiftRight] = PsButton.Select, [PhysicalKey.H] = PsButton.Home, [PhysicalKey.Escape] = PsButton.Home
    };

    public static Dictionary<GameButton, PsButton> DefaultGamepad() => new()
    {
        [GameButton.Up] = PsButton.Up, [GameButton.Down] = PsButton.Down,
        [GameButton.Left] = PsButton.Left, [GameButton.Right] = PsButton.Right,
        [GameButton.South] = PsButton.Cross, [GameButton.East] = PsButton.Circle,
        [GameButton.West] = PsButton.Square, [GameButton.North] = PsButton.Triangle,
        [GameButton.L1] = PsButton.L1, [GameButton.R1] = PsButton.R1,
        [GameButton.L2] = PsButton.L2, [GameButton.R2] = PsButton.R2,
        [GameButton.LeftStick] = PsButton.L3, [GameButton.RightStick] = PsButton.R3,
        [GameButton.Select] = PsButton.Select, [GameButton.Start] = PsButton.Start, [GameButton.Guide] = PsButton.Home
    };

    public static string Label(PsButton button) => button switch
    {
        PsButton.Up => "↑", PsButton.Down => "↓", PsButton.Left => "←", PsButton.Right => "→",
        PsButton.Cross => "✕", PsButton.Circle => "○", PsButton.Square => "□", PsButton.Triangle => "△",
        PsButton.Home => "PS", _ => button.ToString()
    };

    public static PhysicalKey KeyboardInput(KeyEventArgs e)
    {
        if (e.PhysicalKey != PhysicalKey.None) return e.PhysicalKey;
        return e.Key switch
        {
            Key.Up => PhysicalKey.ArrowUp, Key.Down => PhysicalKey.ArrowDown,
            Key.Left => PhysicalKey.ArrowLeft, Key.Right => PhysicalKey.ArrowRight,
            Key.Back => PhysicalKey.Backspace, Key.RightShift => PhysicalKey.ShiftRight,
            >= Key.D0 and <= Key.D9 => PhysicalKey.Digit0 + (e.Key - Key.D0),
            _ => Enum.TryParse<PhysicalKey>(e.Key.ToString(), out var key) ? key : PhysicalKey.None
        };
    }

    public static string Label(PhysicalKey key) => key switch
    {
        PhysicalKey.ArrowUp => "↑", PhysicalKey.ArrowDown => "↓",
        PhysicalKey.ArrowLeft => "←", PhysicalKey.ArrowRight => "→",
        >= PhysicalKey.Digit0 and <= PhysicalKey.Digit9 => ((int)(key - PhysicalKey.Digit0)).ToString(),
        _ => key.ToString()
    };

    public static string Label(GameButton button) => button switch
    {
        GameButton.South => "A / ✕", GameButton.East => "B / ○",
        GameButton.West => "X / □", GameButton.North => "Y / △",
        GameButton.LeftStick => "L3", GameButton.RightStick => "R3",
        GameButton.Guide => "Guide / PS", _ => button.ToString()
    };

    public static int Axis(float value, double deadZone)
    {
        double magnitude = Math.Abs(value);
        if (magnitude <= deadZone) return 128;
        double normalized = Math.CopySign((Math.Min(magnitude, 1) - deadZone) / (1 - deadZone), value);
        return (int)Math.Round(128 + normalized * (normalized < 0 ? 128 : 127));
    }
}
