# Z# Player

The Android phone Player uses `com.zombieos.zsharp.mobile`. Choose **Verify and open package** and select a `.zapp`, `.zgame`, `.zmod` or `.zdlc` with one verification file named `SIGNED` or `SIGNED.bin`. Both names are case-sensitive and use the same text format. If your picker allows only one file at a time, select the package first.

Apps and games can contain bytecode or Z# source packaged with `--unbytecode`. Keep the original `.zapp` or `.zgame` extension. Verification covers the exact archive published by the store in either format. Mods and DLC still require compiled packages.

```ini
SHA=<64 hexadecimal digits from the final archive's SHA-256>
URL=https://shop.zombieos.com/projects.html?v=MyPackage%0.0.1
```

The file is UTF-8, at most 4 KiB. Use the project slug, a literal `%` separator and a three- or four-part numeric version. Versions are matched exactly. Both URL forms work.

- `https://shop.zombieos.com/projects.html?v=MyPackage%0.0.1` identifies a store listing. The Player looks up the slug through the [public catalog API](https://shop.zombieos.com/js/catalog.js), checks the published version, Android support, size and SHA-256, then downloads that exact release. Older versions that no longer match the current listing cannot be imported this way.
- `https://shop.zombieos.com/project?v=MyPackage%1.0.0.0` identifies a direct download. The Player sends the separator as `%25` over HTTPS. The server must return the Android-approved archive directly with HTTP 200.

The Player checks the local hash, then streams the store copy, comparing every byte and its hash. This consumes one full download on import. Redirects and HTML in place of an archive fail verification. The two lines alone cannot prove who created them. The store must enforce Android approval on the server. A platform label alone does not prove a review took place.

Saved apps and games are rechecked against their private verification records on every launch, including shortcuts. Offline launches cannot detect a later store withdrawal. Add-ons are checked before installation.

**Google Play update alerts** is optional. When enabled, the Player checks for updates through Google Play on resume and requests a background check every 12 hours. Android controls timing and notification delivery. The update button opens Play.

See the [Android guide](../../../../docs/ANDROID_PORT.md) for local build and test commands.
