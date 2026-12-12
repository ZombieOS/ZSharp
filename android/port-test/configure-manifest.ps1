param(
    [Parameter(Mandatory)] [string]$Source,
    [Parameter(Mandatory)] [string]$Destination,
    [ValidateRange(1, 2100000000)] [int]$VersionCode = 2,
    [ValidatePattern('^[0-9]+(?:\.[0-9]+){1,3}(?:-beta[1-9][0-9]*)?$')] [string]$VersionName = '0.2',
    [switch]$Store
)

$ErrorActionPreference = 'Stop'
$namespace = 'http://schemas.android.com/apk/res/android'
$document = [System.Xml.XmlDocument]::new()
$document.Load((Resolve-Path -LiteralPath $Source).Path)
$manifest = $document.DocumentElement
$application = $manifest.SelectSingleNode('application')
$sdk = $manifest.SelectSingleNode('uses-sdk')
$package = $manifest.GetAttribute('package')
$quest = $package -eq 'com.zombieos.zsharp.vrplayer'
if (-not $quest -and $package -ne 'com.zombieos.zsharp.player') {
    throw "Unexpected player manifest package $package"
}

function Set-AndroidAttribute([System.Xml.XmlElement]$Element, [string]$Name, [string]$Value) {
    $attribute = $Element.GetAttributeNode($Name, $namespace)
    if ($null -eq $attribute) {
        $attribute = $document.CreateAttribute('android', $Name, $namespace)
        [void]$Element.Attributes.Append($attribute)
    }
    $attribute.Value = $Value
}

Set-AndroidAttribute $manifest 'versionCode' $VersionCode
Set-AndroidAttribute $manifest 'versionName' $VersionName
if ($Store) {
    if ($quest) {
        Set-AndroidAttribute $sdk 'minSdkVersion' '29'
        Set-AndroidAttribute $sdk 'targetSdkVersion' '34'
        Set-AndroidAttribute $manifest 'installLocation' 'auto'
        foreach ($item in $application.SelectNodes('meta-data')) {
            if ($item.GetAttribute('name', $namespace) -eq 'com.oculus.supportedDevices') {
                Set-AndroidAttribute $item 'value' 'quest2|quest3|quest3s'
            }
        }
    } else {
        Set-AndroidAttribute $sdk 'targetSdkVersion' '36'
    }
} else {
    $permission = $document.CreateElement('uses-permission')
    Set-AndroidAttribute $permission 'name' 'android.permission.REQUEST_INSTALL_PACKAGES'
    [void]$manifest.InsertBefore($permission, $application)

    $queries = $manifest.SelectSingleNode('queries')
    if ($null -eq $queries) {
        $queries = $document.CreateElement('queries')
        [void]$manifest.InsertBefore($queries, $application)
    }
    foreach ($query in @(
        @{ Action = 'android.intent.action.INSTALL_PACKAGE'; Attribute = 'scheme'; Value = 'content' },
        @{ Action = 'android.intent.action.VIEW'; Attribute = 'mimeType'; Value = 'application/vnd.android.package-archive' }
    )) {
        $intent = $document.CreateElement('intent')
        $action = $document.CreateElement('action')
        $data = $document.CreateElement('data')
        Set-AndroidAttribute $action 'name' $query.Action
        Set-AndroidAttribute $data $query.Attribute $query.Value
        [void]$intent.AppendChild($action)
        [void]$intent.AppendChild($data)
        [void]$queries.AppendChild($intent)
    }

    $provider = $document.CreateElement('provider')
    Set-AndroidAttribute $provider 'name' 'com.zombieos.zsharp.porttest.UpdateApkProvider'
    Set-AndroidAttribute $provider 'authorities' "$package.updates"
    Set-AndroidAttribute $provider 'exported' 'false'
    Set-AndroidAttribute $provider 'grantUriPermissions' 'true'
    [void]$application.AppendChild($provider)
}
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
$document.Save($output)
