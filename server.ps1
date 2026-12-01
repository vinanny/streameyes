# 本机码流页面：提供静态文件，把上传的码流交给 streameye.exe index，并按偏移读原文件字节。

$ErrorActionPreference = "Stop"
$Port = 8766
$Root = $PSScriptRoot
$PublicRoot = Join-Path $Root "public"
$Exe = Join-Path $Root "streameye.exe"
$OpenDir = Join-Path $env:TEMP "streameye-open"
$script:openPath = $null

function Send-Raw($response, [int]$status, [string]$contentType, [byte[]]$bytes) {
  $response.StatusCode = $status
  $response.ContentType = $contentType
  $response.Headers["Cache-Control"] = "no-store"
  $response.ContentLength64 = $bytes.Length
  if ($bytes.Length -gt 0) {
    $response.OutputStream.Write($bytes, 0, $bytes.Length)
  }
  $response.OutputStream.Close()
}

function Send-Json($response, [int]$status, $payload) {
  $json = $payload | ConvertTo-Json -Compress -Depth 6
  Send-Raw $response $status "application/json; charset=utf-8" ([System.Text.Encoding]::UTF8.GetBytes($json))
}

function Send-ErrorMessage($response, [int]$status, [string]$message) {
  Send-Json $response $status @{ error = $message }
}

function Send-File($response, [string]$relativeName) {
  $path = Join-Path $PublicRoot $relativeName
  if (-not (Test-Path -LiteralPath $path)) {
    Send-ErrorMessage $response 404 "未找到"
    return
  }
  $bytes = [System.IO.File]::ReadAllBytes($path)
  $ext = [System.IO.Path]::GetExtension($relativeName).ToLowerInvariant()
  $type = switch ($ext) {
    ".html" { "text/html; charset=utf-8" }
    ".css" { "text/css; charset=utf-8" }
    ".js" { "text/javascript; charset=utf-8" }
    default { "application/octet-stream" }
  }
  Send-Raw $response 200 $type $bytes
}

function Get-UploadExtension($request) {
  $name = [string]$request.QueryString["name"]
  $leaf = [System.IO.Path]::GetFileName($name)
  $ext = [System.IO.Path]::GetExtension($leaf).ToLowerInvariant()
  if ($ext -in @(".mp4", ".m4v", ".264", ".h264")) { return $ext }
  return ".bin"
}

# 保留原扩展名，分析程序才能按 .mp4 走容器解析。
function Save-Upload($request) {
  New-Item -ItemType Directory -Force -Path $OpenDir | Out-Null
  Get-ChildItem -LiteralPath $OpenDir -Force -ErrorAction SilentlyContinue | Remove-Item -Force
  $path = Join-Path $OpenDir ("current" + (Get-UploadExtension $request))
  $body = $request.InputStream
  $output = [System.IO.File]::Create($path)
  try {
    $body.CopyTo($output)
  } finally {
    $output.Close()
    $body.Close()
  }
  return $path
}

function Invoke-Index([string]$path) {
  if (-not (Test-Path -LiteralPath $Exe)) {
    return @{ ok = $false; message = "找不到分析程序" }
  }
  $info = New-Object System.Diagnostics.ProcessStartInfo
  $info.FileName = $Exe
  $info.Arguments = 'index "' + $path.Replace('"', '') + '"'
  $info.UseShellExecute = $false
  $info.CreateNoWindow = $true
  $info.RedirectStandardOutput = $true
  $info.RedirectStandardError = $true
  $info.EnvironmentVariables["STREAMEYE_UTF8"] = "1"
  $utf8 = New-Object System.Text.UTF8Encoding $false
  $info.StandardOutputEncoding = $utf8
  $info.StandardErrorEncoding = $utf8
  $process = New-Object System.Diagnostics.Process
  $process.StartInfo = $info
  [void]$process.Start()
  $stdoutTask = $process.StandardOutput.ReadToEndAsync()
  $stderrTask = $process.StandardError.ReadToEndAsync()
  $process.WaitForExit()
  $stdout = $stdoutTask.Result.Trim()
  $stderr = $stderrTask.Result.Trim()
  if ($process.ExitCode -ne 0) {
    if ([string]::IsNullOrWhiteSpace($stderr)) { $stderr = "无法分析这个文件" }
    return @{ ok = $false; message = $stderr }
  }
  return @{ ok = $true; json = $stdout }
}

function Handle-Open($request, $response) {
  $path = Save-Upload $request
  $result = Invoke-Index $path
  if (-not $result.ok) {
    $script:openPath = $null
    Remove-Item -LiteralPath $path -Force -ErrorAction SilentlyContinue
    Send-ErrorMessage $response 400 $result.message
    return
  }
  $script:openPath = $path
  Send-Raw $response 200 "application/json; charset=utf-8" ([System.Text.Encoding]::UTF8.GetBytes($result.json))
}

function Handle-Bytes($request, $response) {
  if ([string]::IsNullOrEmpty($script:openPath) -or -not (Test-Path -LiteralPath $script:openPath)) {
    Send-ErrorMessage $response 400 "请先打开文件"
    return
  }
  $offsetText = [string]$request.QueryString["offset"]
  $lengthText = [string]$request.QueryString["length"]
  $offset = 0L
  $length = 0L
  $offsetOk = [long]::TryParse($offsetText, [ref]$offset)
  $lengthOk = [long]::TryParse($lengthText, [ref]$length)
  $fileLength = (Get-Item -LiteralPath $script:openPath).Length
  if (-not $offsetOk -or -not $lengthOk -or $offset -lt 0 -or $length -lt 0 -or $length -gt 1048576 -or ($offset + $length) -gt $fileLength) {
    Send-ErrorMessage $response 400 "无法读取这段字节"
    return
  }
  $stream = [System.IO.File]::Open($script:openPath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::Read, [System.IO.FileShare]::Read)
  try {
    [void]$stream.Seek($offset, [System.IO.SeekOrigin]::Begin)
    $bytes = New-Object byte[] ([int]$length)
    $read = 0
    while ($read -lt $bytes.Length) {
      $count = $stream.Read($bytes, $read, $bytes.Length - $read)
      if ($count -le 0) { break }
      $read += $count
    }
    if ($read -ne $bytes.Length) {
      Send-ErrorMessage $response 400 "无法读取这段字节"
      return
    }
  } finally {
    $stream.Close()
  }
  Send-Raw $response 200 "application/octet-stream" $bytes
}

$listener = New-Object System.Net.HttpListener
$listener.Prefixes.Add("http://127.0.0.1:$Port/")
$listener.Start()
Write-Host "码流页面: http://127.0.0.1:$Port/"

try {
  while ($listener.IsListening) {
    $context = $listener.GetContext()
    $request = $context.Request
    $response = $context.Response
    $path = $request.Url.AbsolutePath
    $method = $request.HttpMethod
    try {
      if ($path -eq "/favicon.ico") {
        $response.StatusCode = 204
        $response.OutputStream.Close()
      } elseif ($method -eq "GET" -and ($path -eq "/" -or $path -eq "/index.html")) {
        Send-File $response "index.html"
      } elseif ($method -eq "GET" -and $path -eq "/styles.css") {
        Send-File $response "styles.css"
      } elseif ($method -eq "GET" -and $path -eq "/app.js") {
        Send-File $response "app.js"
      } elseif ($method -eq "POST" -and $path -eq "/api/open") {
        Handle-Open $request $response
      } elseif ($method -eq "GET" -and $path -eq "/api/bytes") {
        Handle-Bytes $request $response
      } else {
        Send-ErrorMessage $response 404 "未找到"
      }
      Write-Host ("{0} {1}" -f $method, $path)
    } catch {
      Write-Host ("ERROR {0} {1}: {2}" -f $method, $path, $_.Exception.Message)
      try {
        if ($response.OutputStream.CanWrite) {
          Send-ErrorMessage $response 500 "服务器暂时无法处理请求"
        }
      } catch {}
    }
  }
} finally {
  $listener.Stop()
  $listener.Close()
}
