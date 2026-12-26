using System.IO;
using System.Text.Json;
using DcsVr.Core;
using Microsoft.Web.WebView2.Core;

namespace DcsVr.App;

internal static partial class WebVerification
{
    /// <summary>DCSVR_SMOKE_INSTALLED=1: the installed copy of a package whose whole check has already run
    /// (scripts/test-release.ps1). What an installation can lose: the page and its bridge start, every page of the rail opens
    /// and fits, the pictures and the manual are there.</summary>
    private static async Task InstalledCheck(CoreWebView2 core, CoreWebView2Environment manual, IntPtr parent, string output, Action<string> log)
    {
        var pages = JsonSerializer.Deserialize<string[]>(JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("JSON.stringify(window.UI.sections.flatMap(s => s.tabs.length ? s.tabs : [s.id]))"))!)!;
        if (pages.Length < 20) throw new IOException("The rail has only " + pages.Length + " pages.");
        foreach (var page in pages)
        {
            var name = JsonSerializer.Serialize(page); await core.ExecuteScriptAsync("window.dcsUi.navigate(" + name + ")"); var state = "";
            for (var attempt = 0; attempt < 100 && state != "ok"; attempt++)
            {
                if (attempt > 0) await Task.Delay(20);
                state = JsonSerializer.Deserialize<string>(await core.ExecuteScriptAsync("(()=>{const e=document.getElementById('panel-'+" + name + ")||document.getElementById('page-'+" + name + ");"
                    + "if(!e||!e.getClientRects().length)return 'not shown';if(document.documentElement.scrollWidth>innerWidth)return 'wider than the window';"
                    + "const missing=[...e.querySelectorAll('img')].filter(i=>i.getClientRects().length&&!(i.complete&&i.naturalWidth));return missing.length?'without its picture '+missing[0].src:'ok';})()"))!;
            }
            if (state != "ok") throw new IOException("The page " + page + " is " + state + ".");
        }
        await ManualView(manual, parent, output, log);
        File.WriteAllText(output + "-checks.json", JsonData.Serialize(new { passed = true, count = pages.Length + 1 }));
        log("Installed copy: " + pages.Length + " pages and the manual.");
    }
}
