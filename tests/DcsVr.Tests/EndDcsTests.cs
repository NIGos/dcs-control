using System.Diagnostics;
using System.Numerics;
using System.Text;
using System.Text.Json;
using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>End DCS across the page (test audit 2026-12-12): the page's echo of the stuck DCS is read exactly or refused,
/// no reply may carry a whole number JavaScript rounds, and real processes are ended through the same path the app
/// uses. The real processes are copies of PING.EXE under a name of their own: no DCS is ever listed or touched.</summary>
static class EndDcsTests
{
    /// <summary>A real start time: UTC ticks of a day in 2025, 18 digits, past the 53 bits a JavaScript number keeps.</summary>
    const long Ticks = 639012345678901234;

    /// <summary>What the page holds after JSON.parse and sends back with JSON.stringify: every number through a double,
    /// strings untouched.</summary>
    internal static string ThroughPage(string json)
    {
        using var document = JsonDocument.Parse(json);
        using var stream = new MemoryStream();
        using (var writer = new Utf8JsonWriter(stream)) Write(document.RootElement, writer);
        return Encoding.UTF8.GetString(stream.ToArray());

        static void Write(JsonElement element, Utf8JsonWriter writer)
        {
            switch (element.ValueKind)
            {
                case JsonValueKind.Object:
                    writer.WriteStartObject();
                    foreach (var property in element.EnumerateObject()) { writer.WritePropertyName(property.Name); Write(property.Value, writer); }
                    writer.WriteEndObject(); break;
                case JsonValueKind.Array:
                    writer.WriteStartArray();
                    foreach (var item in element.EnumerateArray()) Write(item, writer);
                    writer.WriteEndArray(); break;
                case JsonValueKind.Number:
                    var number = element.GetDouble();
                    // JavaScript prints a whole number below 1e21 with all its digits (639012345678901248).
                    if (Math.Abs(number) < 1e21 && number == Math.Floor(number)) writer.WriteRawValue(new BigInteger(number).ToString(System.Globalization.CultureInfo.InvariantCulture));
                    else writer.WriteNumberValue(number);
                    break;
                default: element.WriteTo(writer); break;
            }
        }
    }

    static IReadOnlyList<DcsInstance>? FromPage(string json) { using var document = JsonDocument.Parse(json); return DcsInstance.FromPage(document.RootElement); }

    /// <summary>The instances as the page echoes them: sent in a reply, held by the page, sent back with End DCS.</summary>
    static IReadOnlyList<DcsInstance>? Echo(IEnumerable<DcsInstance> shown)
    {
        using var held = JsonDocument.Parse(ThroughPage(JsonData.Serialize(new { id = "41", ok = true, data = new { dcsRunning = true, dcsStuck = "NoWindow", dcsStuckIds = shown.ToArray() } })));
        return FromPage("{\"instances\":" + held.RootElement.GetProperty("data").GetProperty("dcsStuckIds").GetRawText() + "}");
    }

    static bool Refused(string json)
    {
        try { FromPage(json); return false; }
        catch (InvalidDataException) { return true; }
    }

    public static void Register(Action<string, Action> test, Action<bool, string> require, Action<string> skip, string root)
    {
        test("End DCS: the page's echo of the stuck DCS is read exactly, and a rounded or broken one is refused", () =>
        {
            static string One(string pid, string? ticks) => "{\"instances\":[{\"pid\":" + pid + (ticks is null ? "" : ",\"startTicks\":" + ticks) + "}]}";
            // As the page sends it: the ticks in a string, digit for digit.
            require(FromPage(One("18764", "\"639012345678901234\"")) is [{ Pid: 18764, StartTicks: Ticks }], "exact string");
            require(FromPage("{\"instances\":[{\"pid\":18764,\"startTicks\":\"639012345678901234\"},{\"pid\":31208,\"startTicks\":\"0\"}]}") is [{ Pid: 18764, StartTicks: Ticks }, { Pid: 31208, StartTicks: 0 }], "two, one with an unknown start time");
            // Through the page and back: the same instance, told apart from one started a tick later under the same id.
            var echo = Echo([new(18764, Ticks)]);
            require(echo is [{ Pid: 18764, StartTicks: Ticks }] && echo[0].Same(new(18764, Ticks)) && !echo[0].Same(new(18764, Ticks + 1)), "through the page: exact");
            require(DcsInstance.SameSet(echo!, [new(18764, Ticks)]) && !DcsInstance.SameSet(echo!, [new(18764, Ticks + 1)]), "through the page: the reused id is another DCS");
            // The page's own arithmetic, for the record: both ticks are one JavaScript number.
            require(ThroughPage("[639012345678901234,639012345678901235]") == "[639012345678901248,639012345678901248]", "the double a page holds: " + ThroughPage("[639012345678901234,639012345678901235]"));
            // The ticks as a JSON number were rounded on the way (0.7.6): refused, never matched and never taken for unknown.
            require(Refused(One("18764", "639012345678901248")), "a rounded number");
            require(Refused(One("18764", "639012345678901234")), "a number past 2^53, even with the right digits");
            require(Refused(ThroughPage(One("18764", "639012345678901234"))), "the old reply shape through the page");
            require(Refused(One("18764", "9007199254740992")) && Refused(One("18764", "6.39012345678901248E+17")) && Refused(One("18764", "1.5")) && Refused(One("18764", "-1")), "numbers that are not exact ticks");
            // A number the page holds exactly is read: 0 (unknown) and up to 2^53 - 1.
            require(FromPage(One("18764", "0")) is [{ StartTicks: 0 }] && FromPage(One("18764", "9007199254740991")) is [{ StartTicks: 9007199254740991 }], "numbers the page keeps exact");
            // Broken or missing: refused, not read as 0 (which would match by the id alone).
            foreach (var broken in new string?[] { "\"abc\"", "\"\"", "\"-5\"", "\" 639012345678901234\"", "\"639012345678901234.0\"", "\"6.39e17\"", "\"9223372036854775808\"", "null", "true", "{}", "[\"639012345678901234\"]", null })
                require(Refused(One("18764", broken)), "start time " + (broken ?? "(missing)"));
            foreach (var pid in new[] { "\"18764\"", "1.5", "-1", "4294967296", "null" })
                require(Refused(One(pid, "\"639012345678901234\"")), "process id " + pid);
            require(Refused("{\"instances\":[{\"startTicks\":\"639012345678901234\"}]}") && Refused("{\"instances\":[18764]}"), "no process id");
            // No list at all: End DCS for every DCS of this session, as before the page named them.
            require(FromPage("{}") is null && FromPage("{\"instances\":null}") is null && FromPage("{\"instances\":\"18764\"}") is null && FromPage("[]") is null && FromPage("{\"instances\":[]}") is { Count: 0 }, "no list");
        });

        test("No reply to the page carries a whole number past 2^53: the check names the first one", () =>
        {
            // A reply as the bridge builds it: start ticks as a string, bytes and counters as numbers.
            var reply = JsonData.Serialize(new { id = "41", ok = true, data = new { dcsStuckIds = new[] { new DcsInstance(18764, Ticks) }, freeVramBytes = 25769803776L, missed = 1234567L, ratio = 1.5e300, text = "639012345678901234" } });
            require(JsonData.UnsafeInteger(reply) is null, "the reply as sent: " + JsonData.UnsafeInteger(reply));
            // The same with the ticks as a number (before 0.7.6's fix), an affinity mask of 64 threads, a negative one.
            require(JsonData.UnsafeInteger("{\"id\":\"41\",\"ok\":true,\"data\":{\"dcsStuckIds\":[{\"pid\":18764,\"startTicks\":639012345678901234}]}}") == "$.data.dcsStuckIds[0].startTicks = 639012345678901234", "ticks as a number: " + JsonData.UnsafeInteger("{\"data\":{\"dcsStuckIds\":[{\"pid\":18764,\"startTicks\":639012345678901234}]}}"));
            require(JsonData.UnsafeInteger(JsonSerializer.Serialize(new { plan = new { mask = ulong.MaxValue } })) == "$.plan.mask = 18446744073709551615", "a 64-thread mask");
            require(JsonData.UnsafeInteger("[1,[2,-9007199254740992]]") == "$[1][1] = -9007199254740992", "negative, nested arrays");
            require(JsonData.UnsafeInteger("{\"a\":9007199254740991,\"b\":-9007199254740991,\"c\":0}") is null && JsonData.UnsafeInteger("9007199254740992") == "$ = 9007199254740992", "the limit itself");
            // A fraction or an exponent is approximate by intent; a string is exact.
            require(JsonData.UnsafeInteger("{\"a\":6.39012345678901248E+17,\"b\":123456789012345678.5,\"c\":\"18446744073709551615\"}") is null, "not whole numbers");
        });

        test("End DCS ends the real processes the page was shown, and none when one started since or an id was reused", () =>
        {
            var ping = Path.Combine(Environment.SystemDirectory, "PING.EXE");
            if (!File.Exists(ping)) { skip("no PING.EXE"); return; }
            // A copy under a name no other program has: only this test's processes are listed, read and ended.
            var name = "DcsStandIn-" + Guid.NewGuid().ToString("N")[..12];
            var folder = Directory.CreateDirectory(Path.Combine(root, "end-dcs-real")).FullName;
            var image = Path.Combine(folder, name + ".exe");
            File.Copy(ping, image, true);
            Process Start() => Process.Start(new ProcessStartInfo(image, "-n 30 127.0.0.1") { CreateNoWindow = true, UseShellExecute = false, RedirectStandardOutput = true })!;
            static bool Gone(Process process) => process.WaitForExit(5000);
            var source = DcsProcess.Source;
            var started = new List<Process>();
            try
            {
                DcsProcess.Source = () => DcsProcess.ListSystem(name);
                var first = Start(); started.Add(first);
                var shown = DcsProcess.ReadInstances();
                // The real entry type reads the real start time: 18 digits, past what the page's numbers keep.
                require(shown is [{ } one] && one.Pid == first.Id && one.StartTicks == first.StartTime.ToUniversalTime().Ticks && one.StartTicks > DcsInstance.MaxPageInteger, "the stand-in is listed with its start time: " + string.Join(", ", shown));
                require(JsonData.UnsafeInteger(JsonData.Serialize(new { dcsStuckIds = shown })) is null, "its reply holds no number the page rounds");
                var judged = Echo(shown)!;
                require(judged.SequenceEqual(shown), "the page's echo names the same process: " + string.Join(", ", judged));

                // Another one started after the warning: the pilot confirmed for the first only, so nothing is ended.
                var second = Start(); started.Add(second);
                require(DcsProcess.EndStuck(judged) is { Restarted: true, Ended: 0 } && !first.HasExited && !second.HasExited, "one started since: nothing ended");
                // A warning about the same ids with another start time (an id reused): the same answer. One tick apart
                // is one and the same number on the page, so only exact ticks tell them apart.
                var both = DcsProcess.ReadInstances();
                require(both.Count == 2 && both.All(i => i.StartTicks > DcsInstance.MaxPageInteger), "both listed: " + string.Join(", ", both));
                var stale = both.Select(i => i.Pid == second.Id ? i with { StartTicks = i.StartTicks + 1 } : i).ToArray();
                require(DcsProcess.EndStuck(Echo(stale)!) is { Restarted: true, Ended: 0 } && !first.HasExited && !second.HasExited, "a reused id: nothing ended");
                // The ticks as numbers would have been rounded: the echo is refused before anything is listed.
                var refused = false;
                try { FromPage(ThroughPage("{\"instances\":[" + string.Join(",", both.Select(i => "{\"pid\":" + i.Pid + ",\"startTicks\":" + i.StartTicks + "}")) + "]}")); }
                catch (InvalidDataException) { refused = true; }
                require(refused && !first.HasExited && !second.HasExited, "rounded ticks are refused");

                // Shown both, confirmed for both: both are ended (they have no window, which is what End DCS is for).
                var result = DcsProcess.EndStuck(Echo(both)!);
                require(result is { Ended: 2, Denied: 0, Lingering: 0, Restarted: false } && Gone(first) && Gone(second), "both ended: " + result);
                require(DcsProcess.ReadInstances().Count == 0 && DcsProcess.EndedMessage(result!) == "DCS ended.", "none left");
                // Confirmed again after they went: nothing to end, said as such.
                var again = DcsProcess.EndStuck(Echo(both)!);
                require(again is { Ended: 0, Restarted: false } && DcsProcess.EndedMessage(again!).StartsWith("DCS had already exited", StringComparison.Ordinal), "already gone: " + again);
            }
            finally
            {
                DcsProcess.Source = source;
                foreach (var process in started)
                {
                    try { if (!process.HasExited) { process.Kill(); process.WaitForExit(5000); } } catch (Exception e) when (e is InvalidOperationException or System.ComponentModel.Win32Exception) { }
                    process.Dispose();
                }
                try { File.Delete(image); } catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            }
        });
    }
}
