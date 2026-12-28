using System.IO;
using System.Text.Json;
using DcsVr.Core;
using Microsoft.Win32;

namespace DcsVr.App;

internal sealed partial class WebBridge
{
    // ---- Combinations of buttons and keys (DcsVr.Core.Bindings): their file, and recording one while its dialog is open ----
    private sealed record WatchedKey(string Key, bool Combination, IReadOnlyList<DcsVr.Core.Bindings.BindingInput> Inputs);
    private Task<string>? BindingsRequest(string json)
    {
        if (json.Length > 65536 || !json.Contains("\"bindings\"", StringComparison.Ordinal)) return null;
        string? id; JsonElement data;
        try
        {
            using var doc = JsonDocument.Parse(json);
            if (doc.RootElement.GetProperty("action").GetString() != "bindings") return null;
            id = doc.RootElement.GetProperty("id").GetString();
            data = doc.RootElement.TryGetProperty("data", out var d) ? d.Clone() : default;
        }
        catch (Exception e) when (e is JsonException or KeyNotFoundException or InvalidOperationException) { return null; }
        if (data.ValueKind == JsonValueKind.Object && data.TryGetProperty("step", out var wanted) && wanted.ValueKind == JsonValueKind.String && wanted.GetString() == "importSound") return Task.FromResult(ImportSound(id, data));
        // Listing the devices can take a moment: never on the window's thread.
        return Task.Run(() =>
        {
            try { return Reply(id, BindingsStep(data)); }
            catch (Exception e) when (e is IOException or InvalidDataException or InvalidOperationException or UnauthorizedAccessException or JsonException or KeyNotFoundException or System.ComponentModel.Win32Exception)
            { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
        });
    }
    private static object[] View(DcsVr.Core.Bindings.BindingsFile file) => [.. file.Bindings.Select(b => new { key = b.Action, code = b.Bridge.Code, inputs = b.Inputs, sounds = b.Sounds })];
    private object[]? AppliedCombinations()
    {
        try { return View(DcsVr.Core.Bindings.BindingsFile.LoadApplied(service.StateRoot)); }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException) { return null; }
    }
    private sealed record SentCombination(string Key, DcsVr.Core.Bindings.BindingInput[] Inputs, Dictionary<string, string>? Sounds = null);
    /// <summary>Copies a WAV file the pilot picks (the offline verification names a fixture) beside the combinations.</summary>
    private string ImportSound(string? id, JsonElement data)
    {
        try
        {
            string? path;
            if (offline) path = data.GetProperty("fixture").GetString();
            else
            {
                var dialog = new OpenFileDialog { Title = "Choose a sound (WAV file)", Filter = "WAV sound|*.wav" };
                path = dialog.ShowDialog(owner) == true ? dialog.FileName : null;
            }
            if (path is null) return Reply(id, new { cancelled = true });
            var sound = DcsVr.Core.Bindings.BindingSounds.Import(service.StateRoot, path);
            return Reply(id, new { sound, files = DcsVr.Core.Bindings.BindingSounds.Files(service.StateRoot) });
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or KeyNotFoundException or InvalidOperationException)
        { return JsonData.Serialize(new { id, ok = false, error = e.Message }); }
    }
    private object BindingsStep(JsonElement data)
    {
        var path = DcsVr.Core.Bindings.BindingsFile.PathIn(service.StateRoot);
        switch (data.GetProperty("step").GetString())
        {
            case "list": break;
            case "open": _recorder.Open(); return _recorder.Poll();
            case "record": _recorder.Record(DcsVr.Core.Bindings.RecordMode.Together); return _recorder.Poll();
            case "last": _recorder.Record(DcsVr.Core.Bindings.RecordMode.Last); return _recorder.Poll();
            case "show": _recorder.Record(DcsVr.Core.Bindings.RecordMode.Show); return _recorder.Poll();
            case "stop": _recorder.Stop(); return _recorder.Poll();
            case "poll": return _recorder.Poll();
            case "close": _recorder.Close(); return new { };
            case "playSound":
                var played = data.GetProperty("sound").GetString() ?? "";
                if (!offline && !DcsVr.Core.Bindings.BindingSoundPlayer.Play(service.StateRoot, played)) throw new InvalidOperationException("The sound cannot be played. Its file may be gone, or Windows has no sound device.");
                return new { };
            // Which of the page's keys are held, while the page is open: only their names go to the page.
            case "watch":
                var watched = JsonData.Deserialize<WatchedKey[]>(data.GetProperty("keys").GetRawText()).ToLookup(k => k.Combination, k => new DcsVr.Core.Bindings.KeyBinding(k.Key, k.Inputs));
                _recorder.Watch([.. watched[true]], [.. watched[false]]);
                return new { pressed = _recorder.Pressed() };
            case "pressed": return new { pressed = _recorder.Pressed() };
            case "press" when offline:
                _recorder.Feed(new(JsonData.Deserialize<DcsVr.Core.Bindings.BindingInput>(data.GetProperty("input").GetRawText()), data.GetProperty("down").GetBoolean()));
                return _recorder.Poll();
            case "save":
                var action = data.GetProperty("key").GetString() ?? "";
                if (DcsVr.Core.Bindings.BridgeAction.Find(action) is null) throw new InvalidOperationException("Unknown in-flight key.");
                var inputs = data.GetProperty("inputs") is { ValueKind: JsonValueKind.Array } list ? JsonData.Deserialize<DcsVr.Core.Bindings.BindingInput[]>(list.GetRawText()) : null;
                if (inputs is not null && DcsVr.Core.Bindings.KeyBinding.Problem(inputs) is { } problem) throw new InvalidOperationException(problem);
                var sounds = data.TryGetProperty("sounds", out var chosen) && chosen.ValueKind == JsonValueKind.Object ? JsonData.Deserialize<Dictionary<string, string>>(chosen.GetRawText()) : null;
                if (DcsVr.Core.Bindings.KeyBinding.SoundProblem(action, sounds) is { } soundProblem) throw new InvalidOperationException(soundProblem);
                DcsVr.Core.Bindings.BindingsFile file;
                try { file = DcsVr.Core.Bindings.BindingsFile.Load(path); }
                catch (InvalidDataException e)
                {
                    // Set aside, not lost: a file that cannot be read would refuse every combination from now on.
                    AppLog.Info("Combinations: " + e.Message + " It is kept as bindings.json.unreadable.");
                    File.Move(path, path + ".unreadable", overwrite: true); file = DcsVr.Core.Bindings.BindingsFile.Empty;
                }
                DcsVr.Core.Bindings.BindingsFile.Change(service.StateRoot, file.With(action, inputs, sounds));
                break;
            // Undo, Put back: the whole list as it was. A key that loses its combination this way keeps its sounds too.
            case "replace":
                var restored = DcsVr.Core.Bindings.BindingsFile.Empty;
                try { restored = DcsVr.Core.Bindings.BindingsFile.Load(path); } catch (InvalidDataException) { }
                foreach (var binding in restored.Bindings) restored = restored.With(binding.Action, null);
                foreach (var sent in JsonData.Deserialize<SentCombination[]>(data.GetProperty("bindings").GetRawText()))
                {
                    if (DcsVr.Core.Bindings.BridgeAction.Find(sent.Key) is null) throw new InvalidOperationException("Unknown in-flight key.");
                    if ((DcsVr.Core.Bindings.KeyBinding.Problem(sent.Inputs) ?? DcsVr.Core.Bindings.KeyBinding.SoundProblem(sent.Key, sent.Sounds)) is { } wrong) throw new InvalidOperationException(wrong);
                    restored = restored.With(sent.Key, sent.Inputs, sent.Sounds);
                }
                DcsVr.Core.Bindings.BindingsFile.Change(service.StateRoot, restored);
                break;
            default: throw new InvalidOperationException("Unknown request.");
        }
        var saved = DcsVr.Core.Bindings.BindingsFile.Load(path);
        return new
        {
            bindings = View(saved), keptSounds = saved.KeptSounds,
            tones = DcsVr.Core.Bindings.BindingTone.All.Select(t => new { id = t.Id, name = t.Name }), soundFiles = DcsVr.Core.Bindings.BindingSounds.Files(service.StateRoot),
            slots = DcsVr.Core.Bindings.BridgeAction.All.ToDictionary(a => a.Id, a => a.Sounds.Select(s => new { id = s.Id, name = s.Name }))
        };
    }
}
