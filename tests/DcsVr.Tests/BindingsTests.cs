using System.IO.MemoryMappedFiles;
using System.Text.RegularExpressions;
using DcsVr.Core;
using DcsVr.Core.Bindings;

namespace DcsVr.Tests;

/// <summary>Joystick and keyboard combinations (DcsVr.Core.Bindings): what is held, which combination a press completes,
/// recording, the file and the bridge key's order. Raw Input, DirectInput and SendInput themselves need a PC with devices.</summary>
static class BindingsTests
{
    const string Stick = "{11111111-0000-0000-0000-000000000000}", Throttle = "{22222222-0000-0000-0000-000000000000}";
    static BindingInput Key(int key) => BindingInput.OfKey(key);
    static BindingInput Button(string guid, int button, string name = "Stick") => BindingInput.OfButton(guid, name, button);

    sealed class FakeKeyboard : IKeyOutput
    {
        public HashSet<int> Down = []; public List<string> Sent = []; public int Time; public Action<int>? At;
        public bool Refuses;
        public bool Send(int key, bool down) { if (Refuses) return false; Sent.Add((down ? "+" : "-") + key.ToString("X2")); if (down) Down.Add(key); else Down.Remove(key); return true; }
        public bool IsDown(int key) => Down.Contains(key);
        public void Wait(int milliseconds) { Time += milliseconds; At?.Invoke(Time); }
    }

    public static void Register(Action<string, Action> test, Action<bool, string> require, string root, string repository)
    {
        void Same(IEnumerable<string> actual, string expected, string what) { var text = string.Join(" ", actual); require(text == expected, $"{what}: \"{text}\", not \"{expected}\""); }

        test("Bindings: the modifiers are one key each, whichever side, and repeats are not reported", () =>
        {
            var keyboard = new KeyboardTracker();
            string Apply(int vk, int scan, int flags) => keyboard.Apply(vk, scan, flags) is { } c ? (c.Down ? "+" : "-") + c.Input : ".";
            // Left Ctrl, right Ctrl (E0), left up, right up; right Shift by its scan code; right Alt; a key twice; Windows key and 255.
            Same([Apply(0x11, 0x1D, 0), Apply(0x11, 0x1D, 2), Apply(0x11, 0x1D, 1), Apply(0x11, 0x1D, 3)], "+Ctrl . . -Ctrl", "Ctrl");
            Same([Apply(0x10, 0x36, 0), Apply(0x10, 0x2A, 0), Apply(0x10, 0x36, 1), Apply(0x10, 0x2A, 1)], "+Shift . . -Shift", "Shift");
            Same([Apply(0x12, 0x38, 2), Apply(0x12, 0x38, 3)], "+Alt -Alt", "Alt");
            Same([Apply(0x4B, 0x25, 0), Apply(0x4B, 0x25, 0), Apply(0x4B, 0x25, 1), Apply(0x4B, 0x25, 1)], "+K . -K .", "K");
            Same([Apply(0x5B, 0x5B, 2), Apply(255, 0, 0), Apply(0, 0, 0)], ". . .", "not keys");
            Apply(0x11, 0x1D, 0); Apply(0x4B, 0x25, 0); keyboard.Clear();
            require(!keyboard.Held(BindingKeys.Control) && !keyboard.Held(0x4B), "Still held after the session was locked.");
        });

        test("Bindings: buttons and hats of a controller, a switch left on presses nothing", () =>
        {
            var tracker = new DeviceTracker(new(Stick, "Stick", 40, 1)); var state = new byte[DeviceTracker.StateBytes];
            for (var hat = 0; hat < 4; hat++) BitConverter.TryWriteBytes(state.AsSpan(hat * 4), uint.MaxValue);
            IEnumerable<string> Update() => tracker.Update(state).Select(c => (c.Down ? "+" : "-") + c.Input.ToString().Replace("Stick: ", "").Replace(' ', '_'));
            state[16 + 39] = 0x80; Same(Update(), "", "a switch already on");
            Same(tracker.Held().Select(h => h.ToString()), "Stick: button 40", "held from the start");
            state[16] = 0x80; Same(Update(), "+button_1", "button 1");
            state[16] = 0; state[16 + 50] = 0x80; Same(Update(), "-button_1", "a button the device does not have");
            BitConverter.TryWriteBytes(state, 4500u); Same(Update(), "+hat_1_up +hat_1_right", "a diagonal");
            BitConverter.TryWriteBytes(state, 9000u); Same(Update(), "-hat_1_up", "right");
            BitConverter.TryWriteBytes(state, 0xFFFFu); Same(Update(), "-hat_1_right", "the centre of some drivers");
            BitConverter.TryWriteBytes(state.AsSpan(4), 0u); Same(Update(), "", "a hat the device does not have");
            tracker.Lost(); require(!tracker.Held().Any(), "Held after it was unplugged."); Same(Update(), "", "the first state after connecting again");
            require(DeviceTracker.Points(0, HatDirection.Up) && DeviceTracker.Points(35999, HatDirection.Up) && DeviceTracker.Points(18000, HatDirection.Down) && DeviceTracker.Points(27000, HatDirection.Left) && !DeviceTracker.Points(27000, HatDirection.Up), "Hat directions.");
        });

        test("Bindings: a press completes a combination only with everything else held, and the longer one wins", () =>
        {
            InputDevice[] devices = [new(Stick, "Stick", 32, 1), new(Throttle, "Throttle", 32, 1)];
            KeyBinding panel = new("diagnosticOverlayKey", [Button(Stick, 2)]), engine = new("engineToggleKey", [Button(Throttle, 4, "Throttle"), Button(Stick, 2)]), depth = new("depthBoostToggleKey", [Key(BindingKeys.Control), Button(Stick, 7)]), audio = new("audioToggleKey", [Key(BindingKeys.Control), Key(0x78)]);
            KeyBinding[] all = [panel, engine, depth, audio];
            string Completed(BindingInput pressed, int[] keys, BindingInput[] held, bool down = true) =>
                string.Join(" ", BindingMatcher.Completed(all, new(pressed, down), keys.Contains, held, devices).Select(b => b.Action));
            var b3 = Button(Stick, 2); var b5 = Button(Throttle, 4, "Throttle"); var b8 = Button(Stick, 7);
            require(Completed(b3, [], [b3]) == "diagnosticOverlayKey", "One button.");
            require(Completed(b3, [], [b3], down: false) == "", "Letting go completes nothing.");
            require(Completed(b3, [], [b5, b3]) == "engineToggleKey", "Two devices: only the longer combination.");
            require(Completed(b5, [], [b5, b3]) == "engineToggleKey", "In the other order.");
            require(Completed(b3, [BindingKeys.Shift], [b3]) == "diagnosticOverlayKey", "Buttons alone do not look at the keyboard.");
            require(Completed(b8, [], [b8]) == "" && Completed(b8, [BindingKeys.Control], [b8]) == "depthBoostToggleKey" && Completed(b8, [BindingKeys.Control, BindingKeys.Shift], [b8]) == "", "Exact modifiers with a button.");
            require(Completed(Key(0x78), [BindingKeys.Control, 0x78], []) == "audioToggleKey" && Completed(Key(0x78), [0x78], []) == "", "Keys.");
            require(Completed(Button(Throttle, 2, "Throttle"), [], []) == "", "The same button of another device.");
        });

        test("Bindings: a device with a new GUID is found by its name, never while the old one is connected", () =>
        {
            const string moved = "{33333333-0000-0000-0000-000000000000}"; var wanted = Button(Stick, 2);
            require(BindingMatcher.Is(wanted, Button(moved, 2), [new(moved, "Stick", 32, 1)]), "Not found after a change of USB port.");
            require(!BindingMatcher.Is(wanted, Button(moved, 2), [new(moved, "Stick", 32, 1), new(Stick, "Stick", 32, 1)]), "The twin of a connected stick was taken for it.");
            require(!BindingMatcher.Is(wanted, Button(moved, 2, "Other"), [new(moved, "Other", 32, 1)]) && !BindingMatcher.Is(wanted, Button(moved, 3), []), "Another device or button.");
        });

        test("Bindings: recording ends at the first release, holds four at most and Esc alone cancels", () =>
        {
            var capture = new BindingCapture();
            require(!capture.Apply(new(Key(0x0D), false)) && !capture.Done, "The release of Enter from the menu ended it.");
            for (var i = 0; i < 6; i++) capture.Apply(new(Button(Stick, i), true));
            require(capture.Inputs.Count == 4 && !capture.Apply(new(Button(Stick, 5), false)) && capture.Apply(new(Button(Stick, 1), false)) && capture.Done, "Four inputs, ended by one of them.");
            var cancel = new BindingCapture(); require(cancel.Apply(new(Key(0x1B), true)) && cancel.Cancelled, "Esc cancels.");
            var with = new BindingCapture(); with.Apply(new(Button(Stick, 0), true)); with.Apply(new(Key(0x1B), true)); require(!with.Cancelled && with.Inputs.Count == 2, "Esc after another input is part of it.");
        });

        test("Bindings: the bridge key carries the combination's modifiers and typing never is a combination", () =>
        {
            require(BridgeAction.All.Select(a => a.BridgeKey).SequenceEqual(Enumerable.Range(0x7F, 9)) && BridgeAction.All.All(a => typeof(VrProfile).GetProperty(char.ToUpperInvariant(a.Id[0]) + a.Id[1..])?.PropertyType == typeof(string)), "Every action is an in-flight key of the profile, F16 to F24.");
            require(new KeyBinding("engineToggleKey", [Button(Stick, 1)]).Bridge.Code == "129:0" && new KeyBinding("engineToggleKey", [Key(BindingKeys.Shift), Key(BindingKeys.Control), Button(Stick, 1)]).Bridge.ToString() == "Ctrl+Shift+F18", "Bridge key.");
            foreach (var action in BridgeAction.All) require(NeuralHotkeys.TryParse(new KeyBinding(action.Id, [Button(Stick, 1)]).Bridge.Code, out var key) && NeuralHotkeys.Problem(key) is null, "DCS Control refuses the bridge key of " + action.Id);
            BindingInput[][] refused = [[], [Key(0x4B)], [Key(BindingKeys.Control)], [Key(BindingKeys.Control), Key(BindingKeys.Alt)], [Key(BindingKeys.Alt), Key(0x73)], [Key(0x81)], [Key(0x7F), Button(Stick, 1)], [new BindingInput()], [Button(Stick, 128)], [Button("", 1)], [Button(Stick, 1) with { Key = 65 }], [.. Enumerable.Range(0, 5).Select(i => Button(Stick, i))]];
            for (var i = 0; i < refused.Length; i++) require(KeyBinding.Problem(refused[i]) is not null, $"Accepted: case {i}");
            BindingInput[][] taken = [[Button(Stick, 1)], [Key(BindingKeys.Control), Button(Stick, 1)], [Key(0x4B), Button(Stick, 1)], [Key(BindingKeys.Control), Key(0x4B)], [Key(0x78)], [BindingInput.OfHat(Stick, "Stick", 0, HatDirection.Down)]];
            for (var i = 0; i < taken.Length; i++) require(KeyBinding.Problem(taken[i]) is null, $"Refused: case {i}, {KeyBinding.Problem(taken[i])}");
        });

        test("Bindings: the file is read back as written, and a wrong one says so", () =>
        {
            var path = Path.Combine(root, "bindings.json");
            require(BindingsFile.Load(path).Bindings.Count == 0, "No file: no combinations.");
            var file = BindingsFile.Empty.With("engineToggleKey", [Key(BindingKeys.Control), Button(Stick, 0)]).With("audioToggleKey", [BindingInput.OfHat(Throttle, "Acelerador ñ", 1, HatDirection.Left)]).With("engineToggleKey", [Button(Stick, 6)]);
            file.Save(path); var read = BindingsFile.Load(path);
            require(read.Bindings.Count == 2 && read.Bindings.Zip(file.Bindings).All(p => p.First.Action == p.Second.Action && p.First.Inputs.SequenceEqual(p.Second.Inputs)), "Not the same: " + File.ReadAllText(path));
            require(file.With("engineToggleKey", null).Bindings.Count == 1, "Removing one.");
            var good = File.ReadAllText(path);
            foreach (var bad in new[] { "{", "null", "{}", good.Replace("audioToggleKey", "somethingElse"), good.Replace("\"schemaVersion\": 1", "\"schemaVersion\": 2"), good.Replace("\"button\": 6", "\"button\": 600"), good.Replace("\"Left\"", "7") })
            {
                File.WriteAllText(path, bad); var said = false;
                try { BindingsFile.Load(path); } catch (InvalidDataException) { said = true; }
                require(said, "Read without a word: " + bad);
            }
        });

        test("Bindings: the bridge key is held long enough with its modifiers, and what the pilot holds stays held", () =>
        {
            var keys = new FakeKeyboard(); var held = new HashSet<int>(); using var sender = new BridgeKeySender(held.Contains, keys);
            require(sender.Press(new(0x81, 0)) == BridgePress.Pressed && keys.Time == 250, "A plain press takes " + keys.Time); Same(keys.Sent, "+81 -81", "plain");
            // Ctrl held by the pilot all along: never touched.
            keys.Sent.Clear(); keys.Down.Add(BindingKeys.Control); held.Add(BindingKeys.Control);
            require(sender.Press(new(0x81, 1)) == BridgePress.Pressed, "With Ctrl."); Same(keys.Sent, "+81 -81", "Ctrl held");
            // Let go soon, as pilots do: only then the key is pressed, with the sender's own Ctrl.
            void LetGoAt(int time) { keys.Sent.Clear(); keys.Time = 0; keys.Down.Add(BindingKeys.Control); held.Add(BindingKeys.Control); keys.At = t => { if (t == time) { keys.Down.Remove(BindingKeys.Control); held.Clear(); } }; }
            LetGoAt(50); require(sender.Press(new(0x81, 1)) == BridgePress.Pressed, "Ctrl let go."); Same(keys.Sent, "+11 +81 -81 -11", "Ctrl let go soon");
            // Held for long and let go in the middle of the press: held on until every module has seen the key, or the end of it.
            LetGoAt(430); require(sender.Press(new(0x81, 1)) == BridgePress.Pressed, "Ctrl let go early in the press."); Same(keys.Sent, "+81 +11 -11 -81", "early in the press");
            LetGoAt(500); require(sender.Press(new(0x81, 1)) == BridgePress.Pressed, "Ctrl let go late in the press."); Same(keys.Sent, "+81 -81", "late in the press");
            // A module that looks every 50 ms, whenever it starts and whenever Ctrl is let go, sees one press.
            foreach (var letGo in Enumerable.Range(1, 80).Select(i => i * 10).Where(t => t is <= 400 or > 470))
                for (var phase = 0; phase < 50; phase += 10)
                {
                    LetGoAt(letGo); int presses = 0, next = phase; var was = false; var release = keys.At!;
                    keys.At = t => { release(t); for (; next <= t; next += 50) { var now = keys.Down.Contains(0x81) && keys.Down.Contains(BindingKeys.Control); if (now && !was) presses++; was = now; } };
                    require(sender.Press(new(0x81, 1)) == BridgePress.Pressed && presses == 1, $"Ctrl let go at {letGo} ms, looked at from {phase} ms: {presses} presses.");
                }
            keys.Down.Clear(); held.Clear();
            // Another modifier: waited for, then given up.
            keys.Sent.Clear(); keys.Time = 0; keys.Down.Add(BindingKeys.Shift); keys.At = t => { if (t == 300) keys.Down.Remove(BindingKeys.Shift); };
            require(sender.Press(new(0x81, 0)) == BridgePress.Pressed, "Shift let go in time."); Same(keys.Sent, "+81 -81", "after Shift");
            keys.Sent.Clear(); keys.Time = 0; keys.Down.Add(BindingKeys.Shift); keys.At = null;
            require(sender.Press(new(0x81, 0)) == BridgePress.OtherModifierHeld && keys.Sent.Count == 0, "Pressed with Shift held.");
            keys.Down.Clear(); keys.Refuses = true; require(sender.Press(new(0x81, 0)) == BridgePress.NotTaken, "Refused by Windows.");
            // Closed in the middle of a press: let go, and nothing after it.
            keys.Refuses = false; keys.Sent.Clear(); keys.Time = 0; keys.At = t => { if (t == 50) sender.Dispose(); };
            require(sender.Press(new(0x81, 5)) == BridgePress.NotTaken && keys.Down.Count == 0, "Held after closing: " + string.Join(" ", keys.Sent));
        });

        test("Bindings: an action is pressed inside DCS only when its module listens, once, and the layout is the module's", () =>
        {
            // The module's header is the other half of the contract.
            var header = File.ReadAllText(Path.Combine(repository, "native/dcsqvcull/src/dcsvr_flight_keys.h"));
            foreach (Match m in Regex.Matches(header, @"= (\d+),[ \t]*// (\w+)")) require(FlightKeys.IndexOf(m.Groups[2].Value) == int.Parse(m.Groups[1].Value), m.Value);
            require(Regex.Matches(header, @"= (\d+),[ \t]*// (\w+)").Count == BridgeAction.All.Count && FlightKeys.IndexOf("nothing") == -1, "Every action has its place.");
            foreach (var part in new[] { $"kMagic = 0x{FlightKeys.Magic:X}", $"kVersion = {FlightKeys.Version};", $"kActions = {FlightKeys.Actions};", $"kStaleMs = {FlightKeys.StaleMilliseconds};", $"sizeof(Block) == {FlightKeys.Size}", $"presses) == {FlightKeys.Presses}", $"pressedAt) == {FlightKeys.PressedAt}", $"listening) == {FlightKeys.Listening}", $"taken) == {FlightKeys.Taken}", $"state) == {FlightKeys.State}", "kOff = 0,", "kOn = 1,", "kColorFix = 1,", "kColorEnhanced = 2,", "kFgNative = 0,", "kFgAuto = 1,", "kFg2x = 2,", "kFg3x = 3,", "DcsControl.FlightKeys.%lu" }) require(header.Contains(part), "The header differs: " + part);
            require(FlightKeys.NameOf(42) == @"Local\DcsControl.FlightKeys.42", "Name.");

            var path = Path.Combine(root, "flight-keys.bin"); File.WriteAllBytes(path, new byte[FlightKeys.Size]);
            // Both sides have it open at once, which Windows allows only when each says so.
            MemoryMappedFile Shared() => MemoryMappedFile.CreateFromFile(new FileStream(path, FileMode.Open, FileAccess.ReadWrite, FileShare.ReadWrite), null, 0, MemoryMappedFileAccess.ReadWrite, HandleInheritability.None, false);
            using var other = Shared(); using var module = other.CreateViewAccessor(0, FlightKeys.Size);
            var time = 0; Action? look = null; int engine = 4 * FlightKeys.IndexOf("engineToggleKey");
            using var keys = FlightKeys.Of(Shared(), ms => { time += ms; look?.Invoke(); })!;
            require(module.ReadUInt32(0) == FlightKeys.Magic && module.ReadUInt32(4) == FlightKeys.Version && module.ReadUInt32(8) == FlightKeys.Size, "Made by the reader.");
            require(keys.Press("engineToggleKey") is null && module.ReadInt32(FlightKeys.Presses + engine) == 0 && time == 0, "Nobody listens: nothing is written, the bridge key follows.");
            module.Write(FlightKeys.Listening + engine, 1); module.Write(FlightKeys.Presses + engine, int.MaxValue); module.Write(FlightKeys.Taken + engine, int.MaxValue);
            look = () => { if (time >= 50) module.Write(FlightKeys.Taken + engine, module.ReadInt32(FlightKeys.Presses + engine)); };
            require(keys.Press("engineToggleKey") == BridgePress.Pressed && module.ReadInt32(FlightKeys.Presses + engine) == int.MinValue && time == 50, "Taken at the module's next look, " + time);
            require(Math.Abs(unchecked(Environment.TickCount - module.ReadInt32(FlightKeys.PressedAt + engine))) < 5000, "When it was pressed.");
            require(keys.Press("colorModeKey") is null, "Another action of the same module.");
            require(keys.SwitchOf("engineToggleKey") == new KeySwitch(0, -1) && keys.SwitchOf("nothing") == new KeySwitch(0, -1), "No switch yet."); module.Write(FlightKeys.State + engine, 0xFFFF0102u);
            require(keys.SwitchOf("engineToggleKey") == new KeySwitch(0xFFFF, 0) && keys.SwitchOf("colorModeKey") == new KeySwitch(0, -1), "The last switch, not the state now.");
            look = null; time = 0; require(keys.Press("engineToggleKey") == BridgePress.NotTaken && time > FlightKeys.StaleMilliseconds, "A module that does not answer: said so, and never a second press by keyboard.");
            module.Write(4, FlightKeys.Version + 1); require(FlightKeys.Of(Shared()) is null, "A block of another version.");
            // By name, as in flight: a process id no DCS has.
            if (!OperatingSystem.IsWindows()) return;
            using var named = FlightKeys.Open(-7)!; using var found = MemoryMappedFile.OpenExisting(FlightKeys.NameOf(-7)); using var seen = found.CreateViewAccessor(0, FlightKeys.Size);
            require(seen.ReadUInt32(0) == FlightKeys.Magic && named.Press("engineToggleKey") is null, "The block by its name.");
            seen.Write(FlightKeys.Listening + engine, 2); var answers = new Thread(() => { while (seen.ReadInt32(FlightKeys.Presses + engine) == 0) Thread.Sleep(5); seen.Write(FlightKeys.Taken + engine, 1); }) { IsBackground = true }; answers.Start();
            require(named.Press("engineToggleKey") == BridgePress.Pressed, "Pressed by name."); answers.Join();
        });

        test("Bindings: a profile uses the combinations whose bridge key it holds, and its launch starts the reader for them", () =>
        {
            var state = Path.Combine(root, "bindings-state"); var cli = Directory.CreateDirectory(Path.Combine(root, "bindings-cli")).FullName;
            var file = BindingsFile.Empty.With("engineToggleKey", [Key(BindingKeys.Control), Button(Stick, 0)]).With("audioToggleKey", [Button(Stick, 1)]);
            string Active(VrProfile p) => string.Join(",", file.ActiveIn(p).Select(b => b.Action));
            require(Active(new()) == "" && Active(new() { EngineToggleKey = "129:0" }) == "" && Active(new() { AudioToggleKey = "129:1" }) == "", "Another key, or without its modifier.");
            require(Active(new() { EngineToggleKey = "129:1" }) == "engineToggleKey" && Active(new() { EngineToggleKey = "129:1", AudioToggleKey = "135:0" }) == "engineToggleKey,audioToggleKey", "The bridge key with its modifier.");
            foreach (var action in BridgeAction.All)
            {
                var profile = new VrProfile(); typeof(VrProfile).GetProperty(char.ToUpperInvariant(action.Id[0]) + action.Id[1..])!.SetValue(profile, "200:0");
                require(action.Key(profile) == "200:0", action.Id + " reads another key.");
            }
            var uses = new VrProfile { EngineToggleKey = "129:1" };
            require(BindingsRuntime.BuildStart(state, uses, 42, "C:\\DCS.exe", cli) is null, "No file.");
            file.Save(BindingsFile.PathIn(state)); require(BindingsRuntime.BuildStart(state, uses, 42, "C:\\DCS.exe", cli) is null, "No command line program.");
            File.WriteAllText(Path.Combine(cli, "DcsVr.Cli.exe"), ""); require(BindingsRuntime.BuildStart(state, new(), 42, null, cli) is null, "No combination in use.");
            var start = BindingsRuntime.BuildStart(state, uses, 42, "C:\\DCS.exe", cli)!;
            require(start is { CreateNoWindow: true, UseShellExecute: false } && start.ArgumentList.SequenceEqual(["bindings", "--state", state, "--dcs-pid", "42", "--dcs-exe", "C:\\DCS.exe"]), string.Join(' ', start.ArgumentList));
            require(KeyBinding.Problem([Button(Stick, 1), Button(Stick, 1)]) is not null, "The same button twice.");
        });

        test("Bindings: a change waits for the next apply, and DCS is flown with the applied ones until then", () =>
        {
            var state = Path.Combine(root, "bindings-applied"); var uses = new VrProfile { EngineToggleKey = "129:0" };
            string Applied() => string.Join(",", BindingsFile.LoadApplied(state).ActiveIn(uses).Select(b => b.ToString()));
            BindingsFile.Apply(state); require(!Directory.Exists(BindingsFile.FolderIn(state)) && Applied() == "", "Nothing without a combination.");
            // No applied file yet: what is saved counts as applied, and the first change keeps it so.
            BindingsFile.Empty.With("engineToggleKey", [Button(Stick, 0)]).Save(BindingsFile.PathIn(state)); require(Applied() == "Stick: button 1", Applied());
            BindingsFile.Change(state, BindingsFile.Load(BindingsFile.PathIn(state)).With("engineToggleKey", [Button(Stick, 4)])); require(Applied() == "Stick: button 1", "Waits: " + Applied());
            BindingsFile.Change(state, BindingsFile.Load(BindingsFile.PathIn(state)).With("engineToggleKey", [Button(Stick, 5)])); require(Applied() == "Stick: button 1", "Still: " + Applied());
            BindingsFile.Apply(state); require(Applied() == "Stick: button 6", "Applied: " + Applied());
            BindingsFile.Change(state, BindingsFile.Empty); require(Applied() == "Stick: button 6", "Removed, not applied yet."); BindingsFile.Apply(state); require(Applied() == "", "Removed.");
        });

        test("Bindings: the reader follows DCS's own restart, never a server, another DCS or the one that ended", () =>
        {
            var at = new DateTime(2026, 1, 1); DcsCandidate Dcs(int pid, int second, string? path = "C:\\DCS\\DCS.exe", bool server = false) => new(pid, at.AddSeconds(second), path, server);
            require(BindingsRuntime.Follow([], 1, null) is null && BindingsRuntime.Follow([Dcs(1, 0)], 1, null) is null && BindingsRuntime.Follow([Dcs(2, 1, server: true)], 1, null) is null, "None of these.");
            require(BindingsRuntime.Follow([Dcs(2, 1, "D:\\DCS.exe"), Dcs(3, 0, null)], 1, "C:\\DCS\\DCS.exe") is null, "Another DCS.");
            require(BindingsRuntime.Follow([Dcs(1, 0), Dcs(2, 5), Dcs(3, 9), Dcs(4, 10, "D:\\DCS.exe")], 1, "c:\\dcs\\dcs.exe") == 3, "The newest one from there.");
        });

        test("Bindings: sounds are kept with their combination, only those there are, and the pilot's own are copied", () =>
        {
            var state = Path.Combine(root, "bindings-sounds"); var path = BindingsFile.PathIn(state);
            bool Refused(Action step) { try { step(); return false; } catch (InvalidDataException) { return true; } }
            foreach (var tone in BindingTone.All) require(BindingSounds.Problem(tone.Wave()) is null && tone.Wave().Length > 5000, tone.Id);
            var mine = Path.Combine(Directory.CreateDirectory(Path.Combine(root, "my-sounds")).FullName, "Master caution.wav"); File.WriteAllBytes(mine, BindingTone.All[0].Wave());
            require(BindingSounds.Import(state, mine) == "file:Master caution.wav" && BindingSounds.Import(state, mine) == "file:Master caution.wav", "The same file is one copy.");
            File.WriteAllBytes(mine, BindingTone.All[1].Wave()); require(BindingSounds.Import(state, mine) == "file:Master caution (2).wav" && BindingSounds.Files(state).Count == 2, "Another file of that name.");
            var bytes = BindingTone.All[0].Wave(); bytes[20] = 0x55; File.WriteAllBytes(mine, bytes); require(Refused(() => BindingSounds.Import(state, mine)), "MP3 inside a WAV.");
            foreach (var bad in new byte[][] { [], "ID3 not a wave at all"u8.ToArray(), BindingTone.All[0].Wave()[..40] }) { File.WriteAllBytes(mine, bad); require(Refused(() => BindingSounds.Import(state, mine)), "Not a sound."); }
            require(Refused(() => BindingSounds.Import(state, mine + ".gone")) && BindingSounds.Files(state).Count == 2, "Nothing else was copied.");
            var on = new Dictionary<string, string> { ["on"] = "rising", ["off"] = "file:Master caution.wav" };
            BindingsFile.Empty.With("engineToggleKey", [Button(Stick, 0)], on).With("audioToggleKey", [Button(Stick, 1)], new Dictionary<string, string>()).Save(path);
            var saved = File.ReadAllText(path); var loaded = BindingsFile.Load(path);
            require(loaded.Bindings[0].Sounds is { Count: 2 } s && s["off"] == "file:Master caution.wav" && loaded.Bindings[1].Sounds is null && saved.Split("\"sounds\"").Length == 2, "Written only when there are any.");
            foreach (var bad in new[] { "loud", "file:..\\..\\x.wav", "file:C:x.wav", "file:x.mp3", "file:" }) require(KeyBinding.SoundProblem("engineToggleKey", new Dictionary<string, string> { ["on"] = bad }) is not null, bad);
            require(KeyBinding.SoundProblem("diagnosticOverlayKey", on) is null && KeyBinding.SoundProblem("frameGenModeKey", on) is not null && KeyBinding.SoundProblem("diagnosticOverlayKey", new Dictionary<string, string> { ["pressed"] = "chime" }) is not null, "The states of each.");
            // They belong to the action: kept while it has no combination, unless they are taken out.
            string Kept(BindingsFile file) => string.Join(" ", file.KeptSounds?.Select(k => k.Key + ":" + string.Join(",", k.Value.Select(v => v.Key + "=" + v.Value))) ?? []);
            var without = loaded.With("engineToggleKey", null).With("audioToggleKey", null); without.Save(path);
            require(Kept(BindingsFile.Load(path)) == "engineToggleKey:on=rising,off=file:Master caution.wav" && BindingsFile.Load(path).Bindings.Count == 0, "Kept: " + Kept(without));
            require(Kept(without.With("engineToggleKey", null)) == Kept(without) && without.With("engineToggleKey", null, new Dictionary<string, string>()).KeptSounds is null, "Forgotten only when told.");
            require(without.With("engineToggleKey", [Button(Stick, 3)], on) is { KeptSounds: null, Bindings: [{ Sounds.Count: 2 }] } && loaded.With("engineToggleKey", null, new Dictionary<string, string>()).KeptSounds is null, "With a combination they are its own.");
            var keeps = File.ReadAllText(path); require(!saved.Contains("keptSounds") && keeps.Contains("keptSounds"), "Written only when there are any.");
            foreach (var bad in new[] { keeps.Replace("rising", "loud"), keeps.Replace("engineToggleKey", "somethingElse") }) { File.WriteAllText(path, bad); require(Refused(() => BindingsFile.Load(path)), "Kept sounds that are none."); }
            File.WriteAllText(path, saved.Replace("rising", "loud")); require(Refused(() => BindingsFile.Load(path)), "An unknown sound.");
        });

        test("Bindings: a sound for a state plays only when the module says its key made that change, once", () =>
        {
            var now = 0L; var played = new List<string>(); var told = new List<string>(); var module = new Dictionary<string, KeySwitch>(); var there = true;
            using var feedback = new SoundFeedback(a => there ? module.GetValueOrDefault(a, new(0, -1)) : null, (b, s) => told.Add(b.Action + ":" + s.Id), played.Add, () => now, start: false);
            void Switch(string action, int state) => module[action] = new((module.GetValueOrDefault(action).Count + 1) & 0xFFFF, state);
            KeyBinding Binding(string action, params string[] slots) => new(action, [Button(Stick, 0)], slots.Length == 0 ? null : slots.ToDictionary(s => s, s => action + ":" + s));
            void Played(string expected, string what, string? said = null) { feedback.Poll(); Same(played, expected, what); Same(told, said ?? expected, what + ", told"); played.Clear(); told.Clear(); }
            foreach (var action in BridgeAction.All)
            {
                var binding = Binding(action.Id, [.. action.Sounds.Select(s => s.Id)]); require(action.Sounds.Count > 1, action.Id + " has no states.");
                Switch(action.Id, action.Sounds[^1].State); // by the keyboard, earlier
                foreach (var slot in action.Sounds)
                {
                    feedback.Before(binding); Played("", action.Id + ": before"); Switch(action.Id, slot.State); feedback.After(binding);
                    Played(action.Id + ":" + slot.Id, action.Id + ": " + slot.Name); Played("", action.Id + ": once");
                }
                now += SoundFeedback.Patience; feedback.Poll(); require(!feedback.Poll(), action.Id + ": still waiting"); Switch(action.Id, 0); Played("", action.Id + ": not asked for");
            }
            // The module refuses it; only one of the two has a sound; none has; a mode without a name here.
            var engine = Binding("engineToggleKey", "on"); feedback.Before(engine); feedback.After(engine); Played("", "Refused by the module."); Switch("engineToggleKey", 0); Played("", "No sound for off.", "engineToggleKey:off");
            var silent = Binding("audioToggleKey"); feedback.Before(silent); Switch("audioToggleKey", 1); Played("", "No sounds.", "audioToggleKey:on"); feedback.After(silent);
            var frames = Binding("frameGenModeKey", "auto"); feedback.Before(frames); Switch("frameGenModeKey", 3); Played("", "No sound for 3x.", "frameGenModeKey:3x"); Switch("frameGenModeKey", 4); Played("", "A mode without a name."); feedback.After(frames);
            // Pressed again before the first change is there; the count of switches wraps; DCS gone.
            var dlss = Binding("neuralToggleKey", "on", "off"); module["neuralToggleKey"] = new(0xFFFF, 0); feedback.Before(dlss); feedback.After(dlss); feedback.Before(dlss); feedback.After(dlss);
            Switch("neuralToggleKey", 1); feedback.Poll(); Switch("neuralToggleKey", 0); Played("neuralToggleKey:on neuralToggleKey:off", "Two presses.");
            there = false; Played("", "No DCS."); now += SoundFeedback.Patience; feedback.Poll(); feedback.Before(dlss); require(!feedback.Poll(), "Waits for a DCS that is not there.");
        });

        test("Bindings: the window records everything held together, or only the last of it, or just shows it, and gives up by itself", () =>
        {
            var now = 0L; using var recorder = new BindingRecorder([new(Stick, "Stick", 32, 1)], () => now);
            require(recorder.Poll() is { State: "idle", Devices.Count: 0 }, "Before opening."); recorder.Open(); require(recorder.Poll().Devices.Count == 1, "Devices.");
            recorder.Feed(new(Button(Stick, 0), true)); require(recorder.Poll().Inputs.Count == 0, "Recorded without being asked.");
            recorder.Record(RecordMode.Together); recorder.Feed(new(Button(Stick, 0), true)); recorder.Feed(new(Key(0x4B), true));
            require(recorder.Poll() is { State: "recording", Inputs.Count: 2 }, "Two held."); recorder.Feed(new(Key(0x4B), false)); require(recorder.Poll() is { State: "done", Inputs.Count: 2 }, "Let go.");
            // A stick with a modifier of its own: its button 2, then what it makes of the next one, button 64.
            recorder.Record(RecordMode.Last); recorder.Feed(new(Button(Stick, 4), false)); recorder.Feed(new(Button(Stick, 1), true)); recorder.Feed(new(Button(Stick, 63), true));
            require(recorder.Poll() is { State: "recording", Inputs.Count: 2 }, "Shows both."); recorder.Feed(new(Button(Stick, 1), false));
            require(recorder.Poll() is { State: "done", Inputs: [{ Button: 63 }] }, "Only the last.");
            foreach (var first in new[] { 0, 1, 2, 3, 4 }) recorder.Feed(new(Button(Stick, first), false));
            recorder.Record(RecordMode.Last); foreach (var first in new[] { 0, 1, 2, 3, 4 }) recorder.Feed(new(Button(Stick, first), true));
            recorder.Feed(new(Button(Stick, 0), false)); require(recorder.Poll() is { State: "done", Inputs: [{ Button: 4 }] }, "The last of more than a combination takes.");
            // Shown: held or last held, in order, for as long as it is on; nothing is ever done.
            recorder.Record(RecordMode.Show); require(recorder.Poll() is { State: "showing", Inputs.Count: 0 }, "Nothing yet.");
            recorder.Feed(new(Button(Stick, 1), true)); recorder.Feed(new(Button(Stick, 63), true)); recorder.Feed(new(Button(Stick, 63), false)); recorder.Feed(new(Button(Stick, 1), false));
            now += 60000; require(recorder.Poll() is { State: "showing", Inputs: [{ Button: 1 }, { Button: 63 }] }, "A tap stays to be read.");
            recorder.Feed(new(Key(0x4B), true)); require(recorder.Poll() is { State: "showing", Inputs: [{ Key: 0x4B }] }, "The next press takes its place."); recorder.Feed(new(Key(0x4B), false));
            recorder.Feed(new(Key(0x1B), true)); require(recorder.Poll() is { State: "cancelled", Inputs.Count: 0 }, "Esc ends it."); recorder.Feed(new(Key(0x1B), false));
            recorder.Record(RecordMode.Last); recorder.Feed(new(Key(0x1B), true)); require(recorder.Poll().State == "cancelled", "Esc.");
            recorder.Record(RecordMode.Together); now += 14999; require(recorder.Poll().State == "recording", "Too soon."); now++; require(recorder.Poll().State == "timeout", "Nothing pressed.");
            recorder.Stop(); require(recorder.Poll() is { State: "idle", Inputs.Count: 0 }, "Stopped.");
        });

        test("Bindings: the page is told which of its keys are held, a tap once, and nothing else", () =>
        {
            using var recorder = new BindingRecorder([new(Stick, "Stick", 32, 1), new(Throttle, "Throttle", 32, 1)]);
            var b3 = Button(Stick, 2); var b5 = Button(Throttle, 4, "Throttle");
            void Press(params BindingInput[] inputs) { foreach (var i in inputs) recorder.Feed(new(i, true)); }
            void Release(params BindingInput[] inputs) { foreach (var i in inputs) recorder.Feed(new(i, false)); }
            void Pressed(string expected, string what) => Same(recorder.Pressed().Order(StringComparer.Ordinal), expected, what);
            recorder.Pressed(); // lists the devices
            recorder.Watch([new("engineToggleKey", [b5, b3]), new("diagnosticOverlayKey", [b3])], [new("neuralToggleKey", [Key(BindingKeys.Control), Key(BindingKeys.Shift), Key(0x7B)])]);
            Press(b5); Pressed("", "Half of it."); Press(b3); Pressed("engineToggleKey", "Both: the longer one."); Pressed("engineToggleKey", "Still held.");
            Release(b5); Pressed("", "Let go."); Release(b3); Press(b3); Release(b3); Pressed("diagnosticOverlayKey", "A tap between two looks."); Pressed("", "Once.");
            Press(Key(0x7B)); Pressed("", "Without its modifiers."); Release(Key(0x7B)); Press(Key(BindingKeys.Control), Key(BindingKeys.Shift), Key(0x7B)); Pressed("neuralToggleKey", "An ordinary key.");
            Release(Key(0x7B), Key(BindingKeys.Shift), Key(BindingKeys.Control)); Press(Key(0x4B)); Pressed("", "A key that is not on the page.");
            require(recorder.Poll().Inputs.Count == 0, "Nothing is recorded.");
            Press(b3); recorder.Watch([], []); Pressed("", "Another page.");
            var refused = false; try { recorder.Watch([new("engineToggleKey", [])], []); } catch (InvalidOperationException) { refused = true; } require(refused, "An empty combination.");
        });
    }
}
