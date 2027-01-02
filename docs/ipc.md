<!--
Copyright (C) 2026 ItsJokerZz

This program is free software; you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the
Free Software Foundation; either version 3, or (at your option) any
later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; see the file COPYING. If not, see
<http://www.gnu.org/licenses/>.
-->

# IPC commands

nexHEN listens for commands over TCP, so a homebrew app, a plugin or a tool on your PC can ask it to do things such as unjail the open game, install a package or close a game. Everything here works the same on PS4 and PS5.

- [Ports](#ports)
- [Commands](#commands)
- [C++ client](#c-client)
- [Unjail and rejail](#unjail-and-rejail)
- [Other commands](#other-commands)
- [From a plugin](#from-a-plugin)
- [Toolbox commands](#toolbox-commands)
- [Request format](#request-format)

## Ports

| Port | Who can use it | Commands |
| --- | --- | --- |
| 9028 | Programs on the console and every device on your network | The [commands](#commands) below |
| 9030 | Programs on the console only (`127.0.0.1`) | The same, plus the [toolbox commands](#toolbox-commands) |

> [!WARNING]
> Port 9028 has no password. Keep it inside your own network and never forward it to the internet.

## Commands

| Command | Number | Arguments | What it does |
| --- | --- | --- | --- |
| `UNJAIL_APP` | `0xDEADBEEF` | none | Gives the open game or app root rights and access to the whole file system |
| `REJAIL_APP` | `0xBEEEEEEF` | none | Puts its original rights back |
| `EXIT_APP` | `1` | none | Closes the open game or app |
| `INSTALL_PKG` | `2` | text: a package, a folder or an http(s) link | Adds it to the [package installer](features.md#package-installer) queue |
| `APP_INFO` | `7` | text: a title ID | Returns the content ID and the version of an installed title, one per line |
| `PRX_LOAD` | `8` | text: a process name, text: a module path | Loads a module into that process and returns its handle |
| `PRX_UNLOAD` | `9` | text: a process name, number: the handle | Unloads it and returns `0` |

Each connection carries one command. nexHEN answers with a status (`0` means it worked) and sometimes a line of text, then closes the connection.

## C++ client

This is all you need to send commands. It only uses normal sockets, so the same code runs on the console and on a PC.

```cpp
#include <arpa/inet.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

enum : uint32_t {
  UNJAIL_APP = 0xDEADBEEF,
  REJAIL_APP = 0xBEEEEEEF,
  EXIT_APP = 1,
  INSTALL_PKG = 2,
  APP_INFO = 7,
  PRX_LOAD = 8,
  PRX_UNLOAD = 9
};

std::string word(uint32_t value) {
  value = htonl(value);
  return std::string((const char *)&value, sizeof(value));
}

std::string number(int32_t value) {
  return std::string(1, 0) + word((uint32_t)value);
}

std::string flag(bool value) {
  return std::string(1, 2) + std::string(1, value ? 1 : 0);
}

std::string text(const std::string &value) {
  return std::string(1, 3) + word((uint32_t)value.size()) + value;
}

struct Hen {
  std::string ip = "127.0.0.1";
  uint16_t port = 9028;
  std::string reply = "";

  bool send(uint32_t command, const std::string &arguments = "") {
    const std::string request = word(command) + arguments;
    sockaddr_in address{};
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    reply.clear();

    if (fd < 0)
      return false;

    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = inet_addr(ip.c_str());

    if (connect(fd, (sockaddr *)&address, sizeof(address)) == 0 &&
        ::send(fd, request.data(), request.size(), 0) ==
            (ssize_t)request.size()) {
      char buffer[1024];
      ssize_t count;

      shutdown(fd, SHUT_WR);

      while ((count = recv(fd, buffer, sizeof(buffer), 0)) > 0)
        reply.append(buffer, (size_t)count);
    }

    close(fd);

    if (reply.size() < 4)
      return false;

    const bool worked = reply.substr(0, 4) == word(0);

    reply.erase(0, 4);

    return worked;
  }
};
```

`number`, `flag` and `text` build the arguments; join several with `+`. `send` returns whether the command worked, and `reply` holds the text that came back, which says what went wrong if it didn't.

## Unjail and rejail

A game normally runs in a sandbox and only sees its own files. Unjail it, do what you need, then rejail it. This code runs inside the game or app:

```cpp
bool read_outside_sandbox(const char *path, std::string &content) {
  Hen hen;
  FILE *file = nullptr;

  if (hen.send(UNJAIL_APP) && access("/mnt/sandbox", F_OK) == 0)
    file = fopen(path, "rb");

  hen.send(REJAIL_APP);

  if (!file)
    return false;

  char buffer[4096];
  size_t count;

  while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0)
    content.append(buffer, count);

  fclose(file);

  return true;
}
```

From a PC, give it the console's IP address. This unjails whatever game or app is open:

```cpp
int main() {
  Hen hen{"192.168.1.50"};

  return hen.send(UNJAIL_APP) ? 0 : 1;
}
```

- **They act on the open game or app**, not on the program that sends the command. While nexHEN is loading plugins at the start of a game, that is the game being started.
- **Check that it worked.** Both commands answer `0` once nexHEN has handled them, even if no game was open. `/mnt/sandbox` can't be seen from inside a game's sandbox, so `access("/mnt/sandbox", F_OK)` tells you. The console also shows a notification.
- **`/app0` is gone while a game is unjailed**, because paths start at the console's real root. Use `/mnt/sandbox/<title ID>_000/app0` (the number can differ), or rejail first. Files that are already open stay open, as in the example.
- **You don't need it for `/data`.** nexHEN already lets games see that folder.
- **Rejail before nexHEN restarts.** It keeps the original rights in memory, so after a daemon restart it can't put them back until the game is closed and opened again.

Homebrew made for etaHEN can send etaHEN's own 2576-byte jailbreak request to port 9028. nexHEN unjails the open app and answers with four zero bytes.

## Other commands

```cpp
void examples() {
  Hen hen{"192.168.1.50"};

  if (hen.send(APP_INFO, text("CUSA00001")))
    printf("%s\n", hen.reply.c_str());

  if (!hen.send(INSTALL_PKG, text("/mnt/usb0/pkgs/game.pkg")))
    printf("Not queued: %s\n", hen.reply.c_str());

  hen.send(INSTALL_PKG, text("http://192.168.1.20:8000/game.pkg"));

  if (hen.send(PRX_LOAD,
               text("eboot.bin") + text("/data/nexHEN/plugins/example.prx"))) {
    const int handle = (int)strtoll(hen.reply.c_str(), nullptr, 10);

    if (handle > 0)
      hen.send(PRX_UNLOAD, text("eboot.bin") + number(handle));
    else
      printf("Not loaded: 0x%08X\n", (unsigned)handle);
  }

  hen.send(EXIT_APP);
}
```

- `INSTALL_PKG` answers as soon as the package is queued; the install runs in the background. A folder has to be one [nexHEN looks in](configuration.md#where-nexhen-looks-for-files).
- `PRX_LOAD` and `PRX_UNLOAD` answer `0` when the process was found, so check the number that comes back. A handle is above 0; anything else means it didn't load, usually with the system's error code. They start and stop the module like the system does, without calling `plugin_load` or `plugin_unload`.
- Paths are on the console, also when you send from a PC.

## From a plugin

The [nexHEN Plugin SDK](https://github.com/ItsJokerZz/nexHEN_Plugins_SDK) already has these calls, so a plugin doesn't need the client above. They also work on a PS4 running GoldHEN.

```cpp
struct jailbreak_backup backup;

if (sys_sdk_jailbreak(&backup) == 0) {
  FILE *file = fopen("/user/example.txt", "rb");

  sys_sdk_unjailbreak(&backup);

  if (file)
    fclose(file);
}
```

## Toolbox commands

The toolbox uses these on port 9030, which only programs on the console can reach. They follow the toolbox, so their numbers can change between versions; [ipc.h](../source/common/headers/ipc.h) has the current ones.

| Command | Number | Arguments | What it does |
| --- | --- | --- | --- |
| `ACTION` | `0` | number: the action, then its own arguments | Runs one of the actions below |
| `SET_SETTING` | `3` | text: the setting, flag or number: the value | Changes a [config.ini](configuration.md#configini) setting. Without a value, an on/off setting is switched |
| `SET_PAYLOAD` | `4` | text: the name, flag: on or off, flag: autoload | Starts or stops a payload, or sets its autoload if the last flag is `true` |
| `SET_PLUGIN` | `5` | number: a PID or `-1` for the open game, text: the name or path, flag: on or off, text: a title ID | Loads or unloads a plugin. With a title ID or `DEFAULT`, sets its autoload instead |
| `LIST` | `6` | number: the list, flag: refresh it first, text: a title ID | Returns one of the lists below |

A setting's name is its section in `config.ini`, a dot and its key, such as `overlay.fps`. A few sections are shorter here:

| Section | In a setting's name |
| --- | --- |
| `[overlay.colors]` | `overlay.color.` |
| `[overlay.temperatures]` | `overlay.temps.` |
| `[overlay.layout]` | `overlay.` |
| `[general]` | nothing, only the key |
| `[general.debug]` | `debug.` |
| `[general.home_screen]` | `home_screen.` |
| `[general.shortcuts]` | `shortcuts.` |

This turns on the overlay with its FPS counter, then prints the payload list:

```cpp
void show_fps() {
  Hen toolbox{"127.0.0.1", 9030};

  toolbox.send(3, text("overlay.enable") + flag(true));
  toolbox.send(3, text("overlay.fps") + flag(true));

  if (toolbox.send(6, number(0)))
    printf("%s\n", toolbox.reply.c_str());
}
```

| Action | Arguments | What it does |
| --- | --- | --- |
| `0` | none | Reload ShellUI |
| `1` | none | Restart the daemon |
| `2` | number: `0` release, `1` nightly, `2` previous build | Update nexHEN, or go back to the build from before the last update |
| `3` | none | Sync the clock |
| `4` | none | Get ready for rest mode |
| `5` | number: a cheat's place in the cheat list, from 0 | Turn a cheat on or off |
| `6` | number: the cheat source | Download the open game's cheats |
| `7` | number: the cheat source | Download every cheat |
| `8` | text: a name, text: its path | Start a payload. One that nexHEN lists is stopped if it is already running |
| `9` | text: payload names, one per line | Set the payload order |
| `10` | text: a package | Remove it from the install queue. Without it, clear the queue |
| `11`, `12` | text: a title ID, a space and the patch's key | Turn a game patch on or off |
| `13` | number: the patch source | Download game patches |
| `14` | none | Unload nexHEN |
| `15` | none | Add installed games and DLC missing from the console's database |
| `16` | text: a title ID, text: the new name | Rename a game. An empty name brings its own name back. Without arguments, put back the saved names the console changed |
| `17` | none | Returns `busy` while `15` or `16` is still running, then one line for each changed table: the database, a space and the table |

| List | What comes back |
| --- | --- |
| `0` | Payloads (XML) |
| `1` | Plugins (XML) |
| `2` | Packages |
| `3` | The install queue |
| `4` | Cheats for the open game |
| `5` | Installed titles and their versions (JSON) |
| `6` | Game patches for the title ID, or the open game |
| `7` | Running downloads |
| `8` | The installed size of the title ID, in bytes |
| `9` | Running apps and the plugins in them (XML) |

## Request format

For other languages. Every number is big-endian.

A request is the command number (4 bytes), then each argument as a type byte and its value:

| Type | Value |
| --- | --- |
| `0` number | 4 bytes |
| `2` flag | 1 byte, `0` or `1` |
| `3` text | its length (4 bytes), then the text without a closing zero. Up to 1023 bytes, or 16384 for `ACTION` |

`APP_INFO` for `CUSA00001` looks like this:

```text
00 00 00 07  03  00 00 00 09  43 55 53 41 30 30 30 30 31
```

The answer is the status (4 bytes), then text until the connection closes:

| Status | Meaning |
| --- | --- |
| `0` | It worked, or for the commands noted above, it was handled |
| `1` | It failed; the text says why |
| `2` | There is no setting with that name on this console |

nexHEN takes one connection at a time and drops one that sends nothing for 15 seconds.
