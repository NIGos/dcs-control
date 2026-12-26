using DcsVr.Core;

namespace DcsVr.Tests;

/// <summary>What Last flight says of the CPU Boost helper, from its status.json.</summary>
static class BoostReportTests
{
    public static void Register()
    {
        static BoostResult Result(string state, string? cpuBoost, params string[] errors) =>
            LastFlight.ParseBoostStatus("{\"updatedAt\":\"2026-10-05T17:43:18+00:00\",\"state\":\"" + state + "\"," + (cpuBoost is null ? "" : "\"cpuBoost\":" + cpuBoost + ",") + "\"changed\":[],\"restored\":0,\"errors\":" + System.Text.Json.JsonSerializer.Serialize(errors) + "}")!.Result;
        static bool Ran(BoostResult boost)
        {
            var end = DateTimeOffset.Now;
            return FlightFeatures.Read(new FlightSummary(end.AddMinutes(-30), end, true, 1, null, null, null, null, boost, null)).ContainsKey("cpuBoost");
        }
        Test("Last flight: CPU Boost ran while its helper still waits to put things back, and not when it was off", () =>
        {
            Require(Ran(Result("active", "true")) && Ran(Result("restored", "true")), "on: it ran, before and after the restore");
            Require(Ran(Result("restored", null)), "an older helper's file counts as before");
            Require(!Ran(Result("restored", "false")) && !Ran(Result("active", "false")), "off: the helper ran for Free video memory alone");
            Require(!Ran(Result("timeout", "true")), "no DCS was found");
        });
        Test("Last flight: the CPU Boost helper's problems are named as they are, administrator rights only where they help", () =>
        {
            Require(Result("restored", "true").Problems is null);
            var rights = Result("restored", "true", "msedge (PID 12): Access is denied. (it may need the administrator rights option)", "msedge (PID 13): Access is denied. (it may need the administrator rights option)",
                "Close Discord (PID 14): Access is denied. (it may need administrator rights)").Problems;
            Require(rights == "msedge, Discord may need administrator rights", rights ?? "null");
            var reopen = Result("restored", "false", "Reopen Spotify: the program is no longer at its place.").Problems;
            Require(reopen == "Reopen Spotify: the program is no longer at its place", reopen ?? "null");
            // Administrator rights were on: the helper does not suggest them, so the page does not either.
            var refused = Result("restored", "true", "Service (PID 4): Access is denied.").Problems;
            Require(refused == "Service (PID 4): Access is denied", refused ?? "null");
        });
    }
}
