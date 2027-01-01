$ErrorActionPreference = 'Stop'
$port = Join-Path $PSScriptRoot '../mobile/android/mobile'
$namespace = 'http://schemas.android.com/apk/res/android'
$output = [System.IO.Path]::GetTempFileName()
try {
    foreach ($quest in $false, $true) {
        foreach ($store in $false, $true) {
            $edition = if ($quest) { '../vr' } elseif ($store) { 'player' } else { 'development' }
            $source = "$edition/AndroidManifest.xml"
            $template = Join-Path $port $source
            $expectedId = if ($quest) { 'com.zombieos.zsharp.vrplayer' } elseif ($store) {
                'com.zombieos.zsharp.mobile'
            } else { 'com.zombieos.zsharp.player' }
            foreach ($overrides in @{}, @{VersionCode = 42}, @{VersionName = '2.1.0.0-beta1'}) {
                & (Join-Path $PSScriptRoot 'configure-android-manifest.ps1') -Source $template -Destination $output -Store:$store @overrides
                $document = [System.Xml.XmlDocument]::new()
                $document.Load($output)
                $manifest = $document.DocumentElement
                if ($manifest.GetAttribute('package') -cne $expectedId) { throw "Wrong application ID for $edition" }
                $legacy = $manifest.SelectNodes('application/activity-alias') | Where-Object {
                    $_.GetAttribute('name', $namespace) -ceq 'com.zombieos.zsharp.porttest.MainActivity' -and
                    $_.GetAttribute('targetActivity', $namespace) -ceq 'com.zombieos.zsharp.mobile.MainActivity'
                }
                if ([bool]$legacy -ne ($quest -or !$store)) { throw "Incorrect legacy shortcut support for $edition" }
                $activities = $manifest.SelectNodes('application/activity') | ForEach-Object { $_.GetAttribute('name', $namespace) }
                if ('com.zombieos.zsharp.mobile.MainActivity' -notin $activities -or
                    'com.zombieos.zsharp.mobile.GameActivity' -notin $activities) { throw "Missing launcher or player activity" }
                $alerts = $manifest.SelectNodes('uses-permission') | Where-Object {
                    $_.GetAttribute('name', $namespace) -eq 'android.permission.POST_NOTIFICATIONS'
                }
                $job = $manifest.SelectNodes('application/service') | Where-Object {
                    $_.GetAttribute('name', $namespace) -eq 'com.zombieos.zsharp.mobile.PlayUpdateJob' -and
                    $_.GetAttribute('permission', $namespace) -eq 'android.permission.BIND_JOB_SERVICE'
                }
                if ([bool]$alerts -ne ($store -and !$quest) -or [bool]$job -ne ($store -and !$quest)) {
                    throw "Play update alerts configured for wrong edition in $source"
                }
                $code = if ($overrides.VersionCode) { $overrides.VersionCode } else { 11 }
                $name = if ($overrides.VersionName) { $overrides.VersionName } else { '2.0.0.0' }
                if ($manifest.GetAttribute('versionCode', $namespace) -ne "$code" -or
                    $manifest.GetAttribute('versionName', $namespace) -ne $name) {
                    throw "Unexpected player version for $source (store=$store, expected $code / $name)"
                }

                $sdk = $manifest.SelectSingleNode('uses-sdk')
                $minimum = if ($store -and $quest) { '29' } else { '26' }
                $target = if (!$store) { '35' } elseif ($quest) { '34' } else { '36' }
                if ($sdk.GetAttribute('minSdkVersion', $namespace) -ne $minimum -or
                    $sdk.GetAttribute('targetSdkVersion', $namespace) -ne $target) {
                    throw "Unexpected SDK for $source (store=$store)"
                }
                $permissions = $manifest.SelectNodes('uses-permission') | Where-Object {
                    $_.GetAttribute('name', $namespace) -eq 'android.permission.REQUEST_INSTALL_PACKAGES'
                }
                $providers = $manifest.SelectNodes('application/provider') | Where-Object {
                    $_.GetAttribute('name', $namespace) -eq 'com.zombieos.zsharp.mobile.UpdateApkProvider'
                }
                if ([bool]$permissions -eq $store -or [bool]$providers -eq $store) {
                    throw "Unexpected self-update configuration for $source (store=$store)"
                }
            }
        }
    }
    Write-Output 'Player manifest tests passed'
} finally {
    Remove-Item -LiteralPath $output
}
