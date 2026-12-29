# Claude Deck

A touchscreen stream deck for Windows with first-class **Claude Code** controls, built on a
**Waveshare ESP32-S3-Touch-LCD-5** (5", 800×480).

The deck follows the app in front of you and shows a panel for it: Claude Code, ChatGPT,
Spotify, Teams, Zoom, VS Code, your browser, and a general Windows panel. When Claude Code
asks for permission or asks you a multiple-choice question, the deck shows it with
**Approve / Deny** or answer buttons. When someone calls you on Teams, the deck shows the
caller with **Decline / Audio / Video**.

![Claude Deck screens](docs/screens.png)

## Features

- **App-aware panels.** The deck switches to the panel for the app in front. Each panel uses
  its app's colors and a matching font. A Home screen shows every deck; tap one to open that app.
- **Claude Code.**
  - Status chip on the panel: Ready / Working / Needs you / Approval.
  - Approve or deny a request right from the deck.
  - Answer multiple-choice questions on the deck.
  - **Guardrails:** only short, single, single-choice questions (up to 4 options) and
    requests short enough to read in full go to the deck. Anything else stays in Claude Code.
  - After 30 s without a tap, the question goes back to Claude Code.
- **Spotify.** Song, artist, album art, progress, play/pause, next/previous, shuffle,
  repeat and volume. Uses Windows' media controls, so no Spotify login is needed.
- **Teams and Zoom meetings.** Mute, camera and raise hand, even while another app is in front.
- **Teams incoming calls.** Accept with video or audio, or decline.
- **Idle screen.** After a while the deck shows the app's logo. Tap to wake, or swipe for other decks.
- **Settings on the deck.** Brightness, idle time, and which decks appear on Home.
- **Customizable.** Every panel comes from one `panels.json` file that you can edit.

## What you need

- A **Waveshare ESP32-S3-Touch-LCD-5** (the 5" 800×480 version) and a USB-C data cable.
- A Windows 10 or 11 PC.
- Optional: [Claude Code](https://code.claude.com), Spotify, Microsoft Teams.

## Install

### 1. Flash the deck (once)

Follow [firmware/README.md](firmware/README.md). It takes about 15 minutes with the Arduino IDE.

### 2. Install the Windows app

1. Download **`ClaudeDeck-Setup-x.y.z.exe`** from the
   [latest release](https://github.com/adoots-m/claude-deck/releases/latest).
2. Run it. It installs just for you and doesn't need admin rights. During setup you can choose:
   - **Start Claude Deck when I sign in** (recommended).
   - **Connect Claude Code.**
3. Plug in the deck. Within a few seconds it connects and shows your current app's panel.

Windows may show a SmartScreen warning because the app isn't code-signed. Click
*More info → Run anyway*.

There's also a portable zip in each release if you'd rather not install anything:
unzip it and run `ClaudeDeck.exe`.

## Using it

Claude Deck runs as an icon near the clock. Click **^** if you don't see it. The dot on the
icon turns green when the deck is connected. Right-click the icon for these options:

| Menu item | What it does |
|---|---|
| *Connect Claude Code* | Adds or removes Claude Deck's hooks in `%USERPROFILE%\.claude\settings.json` (your file is backed up first, and your own hooks are kept). Restart Claude Code afterwards. |
| *Start with Windows* | Starts the app when you sign in. |
| *Pause (to update the deck's firmware)* | Frees the deck's USB port so the Arduino IDE can upload. |
| *Edit panels...* | Opens your `panels.json`. Saved changes reach the deck within a couple of seconds. |
| *Open log* | Opens `%APPDATA%\ClaudeDeck\helper.log`. |
| *Show a test call on the deck* | Previews the incoming-call screen. |

### Claude Code

Once Claude Code is connected:

- **Approve / Deny** appears when Claude Code would show you a permission prompt. If your
  permission mode lets Claude run a command without asking, nothing is sent to the deck.
- **Answer buttons** appear when Claude asks a multiple-choice question.
- **"Answer in terminal instead"** hands the request back to Claude Code right away.
- If the app isn't running, the hooks do nothing and Claude Code behaves normally.

You can change the guardrail limits in `panels.json` under `"claude"`: `timeout_seconds`,
`max_detail_chars`, `max_question_chars`, `max_options` and `max_option_chars`.

### Teams calls

Teams has no official way to tell other apps about incoming calls, so Claude Deck spots
the small ringing window that Teams opens. The caller's name is read from inside that window.

If calls don't show up on your PC:

1. Quit the app.
2. Run `ClaudeDeck.exe --watch-teams` from a terminal in the install folder
   (`%LOCALAPPDATA%\Programs\ClaudeDeck`).
3. Have someone call you.
4. Open an issue with what it prints. You can also adjust `"calls" → "teams"` in `panels.json`
   yourself.

## Customizing panels

Your panels live in `%APPDATA%\ClaudeDeck\panels.json`. The app creates that file from the
default on first run. Each deck looks like this:

```json
{
  "id": "vscode",
  "name": "VS Code",
  "template": "grid",
  "font": "cascadia",
  "match": ["code.exe", "cursor.exe"],
  "open": "code",
  "theme": { "bg": "#1E1E1E", "bar": "#007ACC", "surface": "#2D2D30", "text": "#D4D4D4",
             "muted": "#8C8C8C", "accent": "#007ACC", "danger": "#C74E39", "confirm": "#3C9A5F" },
  "buttons": [
    { "icon": "play", "label": "Run", "hint": "F5", "style": "confirm", "keys": "F5" },
    { "icon": "square", "label": "Stop", "hint": "⇧F5", "style": "danger", "keys": "SHIFT+F5" }
  ]
}
```

| Field | Meaning |
|---|---|
| `template` | `grid` (up to 4×3 buttons), `meeting` (3 big buttons) or `media` (Spotify screen) |
| `match` | program names that show this deck when they're in front |
| `title_match` | alternatively, words in the window title |
| `open` | what a Home tile opens if the app isn't running (program, URL or URI like `spotify:`) |
| `font` | `inter`, `figtree`, `roboto` or `cascadia` |
| `labels` / `hints` | set to `false` to show icons only |

Each entry in `buttons` takes these fields:

| Field | Meaning |
|---|---|
| `keys` | shortcut the deck types, like `"CTRL+SHIFT+P"`; separate a sequence with commas: `"CTRL+K,S"` |
| `text` | text the deck types, like `"/clear\n"` |
| `media` | `PLAY_PAUSE`, `NEXT`, `PREV`, `VOL_UP`, `VOL_DOWN` or `MUTE` |
| `helper` | `{"focus": ["ms-teams.exe"], "keys": "CTRL+SHIFT+M"}` brings that app forward, presses the keys, then returns you to where you were |
| `icon` | any icon from the list in `firmware/ClaudeDeck/icons_map.h` |
| `style` | `normal`, `accent`, `outline`, `danger` or `confirm` |
| `span` | `[columns, rows]`, like `[2, 2]` for a big button |

Top-level settings:
- `idle_seconds`: default idle time. The deck's own Settings screen can override it.
- `fallback`: the deck to show for apps that no deck matches.

Logos and fonts are built into the firmware. New decks without a logo show their name instead.

## Building from source

**Run from source:**

```bat
cd helper
py -m pip install -r requirements.txt
python claude_deck.py --console
```

From source, the app uses `helper\panels.json`.

**Build the .exe and installer:** run `helper\build_exe.bat`. It needs Python 3.11 or newer.
It builds the installer too if [Inno Setup 6](https://jrsoftware.org/isinfo.php) is installed.

**Make a release:**
1. Set `HELPER_VERSION` in `helper/claude_deck.py`, for example `v1.0.1`.
2. Commit, then tag and push:

   ```
   git tag v1.0.1
   git push --tags
   ```

GitHub Actions then runs the tests, builds and self-tests `ClaudeDeck.exe`, and publishes
the installer and portable zip as a release.

**Tests:** `python tests/test_calls.py` and `python tests/test_claude_bridge.py`. They run
on Linux or macOS with `pyserial` and `pillow` installed (they use a virtual serial port).

## How it works

```
┌──────────────┐  USB: keyboard + media keys  ┌──────────────┐
│  Claude Deck │ ───────────────────────────► │  Windows PC  │
│  (ESP32-S3)  │ ◄──────────────────────────► │ ClaudeDeck   │
└──────────────┘  USB serial: JSON lines      │  .exe (tray) │
                                              └──────┬───────┘
                          Claude Code hooks ─────────┘ (localhost:47421)
```

The deck acts as a USB keyboard, so plain shortcut buttons work even without the app. The
app adds everything else over a serial link: app following, Spotify, Claude Code, calls and
the clock.

## License

MIT. See [LICENSE](LICENSE). Third-party components, fonts and trademark notices are listed in
[THIRD_PARTY.md](THIRD_PARTY.md). Claude Deck is an independent project and is not affiliated
with Anthropic or any other company whose app it supports.
