using System.Reflection;

namespace DcsVr.Core;

/// <summary>Product version from Directory.Build.props, so reports, packages and scripts share one source.</summary>
public static class ProductInfo
{
    private static readonly string Informational = typeof(ProductInfo).Assembly.GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion
        ?? throw new InvalidOperationException("The assembly has no product version.");

    /// <summary>The version alone ("0.7.2-preview"), without the commit.</summary>
    public static string Version { get; } = Informational.Split('+')[0];

    /// <summary>The git commit this build was made from (the informational version's "+&lt;commit&gt;"); null for a build
    /// without git, such as one from the sources ZIP.</summary>
    public static string? Commit { get; } = CommitOf(Informational);

    /// <summary>"0.7.2-preview (399c117aef7b)", or the version alone without a commit.</summary>
    public static string VersionAndCommit => Commit is { } c ? $"{Version} ({c[..Math.Min(12, c.Length)]})" : Version;

    internal static string? CommitOf(string informational) =>
        informational.Split('+', 2) is [_, var commit] && commit.Length >= 7 && commit.All(char.IsAsciiHexDigit) ? commit.ToLowerInvariant() : null;
}
