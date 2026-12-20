# NanoBar

> [!WARNING]
> This is a **vibe-coded project** built for personal use and experimentation. Expect rough edges, limited configuration, and breaking changes.

NanoBar is a lightweight Windows status bar for [GlazeWM](https://github.com/glzr-io/glazewm). It is a native C++ application that draws directly with the Win32 API.

![NanoBar running with GlazeWM, fastfetch, and btop](public/image-redacted_dot_app.webp)

It provides:

- GlazeWM workspaces, binding modes, pause state, and tiling direction
- CPU, GPU, RAM, network, battery, and weather information
- Media controls and currently playing track information
- Support for multiple monitors

## Memory footprint

The following is an observation from my PC, not a controlled benchmark:

| Project | Runtime approach | Observed memory usage |
|---|---|---:|
| NanoBar | Native C++/Win32 process | **< 10 MB** |
| Zebar | Web-based runtime | **> 70 MB** |

NanoBar's lower footprint comes mainly from using a small native process instead of a web-based runtime. Actual usage can vary by system, configuration, and enabled widgets.

## Design credit

The visual style is inspired by [Zebar Tokyo Silence](https://github.com/y4m3/zebar-tokyo-silence).

## Build

Build on Windows with Visual Studio's C++ tools:

```powershell
cl /utf-8 /std:c++20 /O2 /EHsc main.cpp glazewm.cpp media.cpp sysinfo.cpp /Fe:nanobar.exe /link /SUBSYSTEM:WINDOWS windowsapp.lib
```

## Wire NanoBar to GlazeWM

1. Build `nanobar.exe` and place it somewhere permanent, for example:

   ```text
   C:\Tools\NanoBar\nanobar.exe
   ```

2. Open GlazeWM's configuration file, usually `%USERPROFILE%\.glzr\glazewm\config.yaml`.

3. Add NanoBar to GlazeWM's startup and shutdown commands. Keep the path in single quotes so the Windows backslashes are treated literally:

   ```yaml
   general:
     startup_commands: ['shell-exec C:\Tools\NanoBar\nanobar.exe']
     shutdown_commands: ['shell-exec taskkill /IM nanobar.exe /F']
   ```

   If `general` already has these lists, append the NanoBar commands instead of replacing the existing entries.

4. Reload GlazeWM or restart it. NanoBar connects to GlazeWM over its default local WebSocket endpoint at `127.0.0.1:6123` and creates a bar for each monitor.

You can also start `nanobar.exe` manually after GlazeWM is running. GlazeWM must be running for workspace information and controls to work.
