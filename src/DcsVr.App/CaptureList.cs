// DCSVR_SMOKE_VIDEO_VIEWS=3: the pictures of both videos from one list (DCSVR_VIDEO_LIST), 1280 x 720 at 300 % = 3840 x 2160, sample data only.
using System.IO; using System.Text.Json; using DcsVr.Core; using Microsoft.Web.WebView2.Core;
namespace DcsVr.App;
internal static partial class WebVerification
{
    private static async Task CaptureList(CoreWebView2 core, CoreWebView2Controller controller, ControlService service, string output, string? neural, Action<string> log)
    {
        var listPath = Environment.GetEnvironmentVariable("DCSVR_VIDEO_LIST") ?? throw new IOException("DCSVR_VIDEO_LIST is not set.");
        var folder = Path.GetDirectoryName(output)!; neural = Environment.GetEnvironmentVariable("DCSVR_VIDEO_NEURAL_PATH") ?? neural;
        async Task<string> Run(string script)
        {
            await core.ExecuteScriptAsync("window.capOut='pending';Promise.resolve().then(()=>" + script + ").then(v=>window.capOut='ok:'+(v??''),e=>window.capOut='error:'+e.message)");
            for (var wait = 0; wait < 1500 && await core.ExecuteScriptAsync("window.capOut") == "\"pending\""; wait++) await Task.Delay(20);
            var result = JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("window.capOut"))!;
            return result.StartsWith("ok:", StringComparison.Ordinal) ? result[3..] : throw new IOException("Capture step failed: " + script[..Math.Min(160, script.Length)] + " > " + result);
        }
        GpuInfo.Adapters = () => [new(DemoGpu, "NVIDIA", "32.0.15.0")];
        controller.Bounds = new System.Drawing.Rectangle(0, 0, 3840, 2160); controller.ShouldDetectMonitorScaleChanges = false; controller.RasterizationScale = 3;
        void Route(RuntimeKind? kind, string text) => Readiness.ActiveRouteProvider = () => new(kind, text, TrackingKind.Unknown);
        Route(null, "Pimax Play is running and SteamVR is not.");
        if (neural is not null) await Run("window.dcsUi.saveRuntime(" + JsonSerializer.Serialize(neural) + ")");
        await core.ExecuteScriptAsync("window.captureBase=" + JsonData.ProfileNode(new VrProfile { RefreshFromHeadset = false, HeadsetRefreshHz = 90 }).ToJsonString() + ";");
        await core.ExecuteScriptAsync(File.ReadAllText(Path.Combine(Path.GetDirectoryName(listPath)!, "helpers.js")));
        var pimax = PimaxFovea.SettingsPath; var pimaxText = File.Exists(pimax) ? File.ReadAllText(pimax) : null;
        using var list = JsonDocument.Parse(File.ReadAllText(listPath)); var places = new Dictionary<string, JsonElement>();
        try
        {
            foreach (var entry in list.RootElement.EnumerateArray())
            {
                var name = entry.GetProperty("name").GetString()!;
                if (name.Length == 0 || Path.GetFileName(name) != name) throw new IOException("Not a plain file name: " + name);
                switch (entry.TryGetProperty("host", out var host) ? host.GetString() : null)
                {
                    case null: break;
                    case "pimax": Route(null, "Pimax Play is running and SteamVR is not."); break;
                    case "quest": Route(RuntimeKind.VirtualDesktop, "Virtual Desktop is running and VDXR is the active OpenXR runtime."); break;
                    case "pimax-balanced": if (pimaxText is not null) File.WriteAllText(pimax, pimaxText.Replace("\"piplay_quadviews_fine_type\":", "\"runtime_quadviews_rendering_level\":1,\"piplay_quadviews_fine_type\":")); await Run("window.dcsUi.rereadPimax(false)"); break;
                    case "pimax-custom": if (pimaxText is not null) File.WriteAllText(pimax, pimaxText); await Run("window.dcsUi.rereadPimax(false)"); break;
                    case var other: throw new IOException(name + ": unknown host step " + other);
                }
                // A step's own script goes in as a function: the page's policy (script-src 'self') allows no eval.
                await Run("cap.run(" + entry.GetRawText() + (entry.TryGetProperty("js", out var js) ? ",async()=>{" + js.GetString() + "}" : "") + ")");
                if (entry.TryGetProperty("shot", out var shot) && !shot.GetBoolean()) continue;
                places[name] = JsonDocument.Parse(await Run("cap.places(" + entry.GetRawText() + ")")).RootElement.Clone();
                var picture = await core.CallDevToolsProtocolMethodAsync("Page.captureScreenshot", "{\"format\":\"png\"}");
                await File.WriteAllBytesAsync(Path.Combine(folder, name + ".png"), Convert.FromBase64String(JsonDocument.Parse(picture).RootElement.GetProperty("data").GetString()!));
                log("Video list: " + name);
            }
        }
        finally { if (pimaxText is not null) File.WriteAllText(pimax, pimaxText); }
        await File.WriteAllTextAsync(Path.Combine(folder, "places.json"), JsonSerializer.Serialize(places));
        if (service.Originals.Status() is not { Count: 0, Current: null }) throw new IOException("The capture fixture was not restored.");
    }
}
