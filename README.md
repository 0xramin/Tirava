# Tirava

Offline, CPU-only Windows desktop speech recognition, global dictation, live system-audio captioning, and media transcription application written in strict C99.

[English](#english) | [فارسی](#فارسی)

---

<a id="english"></a>

## English

### Overview

Tirava is a lightweight, fully offline speech-to-text desktop application and command-line tool for Windows 10 and Windows 11 (x64). Built in strict **C99** on top of a quantized CPU inference engine (`dkaraush/tinyasr`) and a native software-rendered UI toolkit (`yappologistic/CUI`), Tirava runs entirely on the CPU without a GPU, cloud account, or external runtime dependencies.

### Features

- **System Tray Popover Interface (`Tirava.exe`)**: Lives cleanly in the Windows notification area without cluttering the taskbar or Alt+Tab. Supports Windows 11 rounded corners, native 4-sided DWM drop shadows, pinning, Light/Dark modes, 8 color accent palettes (`Blue`, `Violet`, `Green`, `Amber`, `Orange`, `Coral`, `Rose`, `Neutral`), and 3 surface styles (`Standard`, `Tinted`, `Contrast`).
- **Native RTL and Persian/Arabic Shaping**: Built-in OpenType complex-script shaping renders Persian, Arabic, Hebrew, Urdu, and mixed RTL/LTR transcripts accurately.
- **Global System-Wide Dictation**:
  - Primary and secondary language shortcuts (keyboard combos, `Mouse4`, `Mouse5`, or `MiddleClick`).
  - Three activation modes: `Toggle`, `Hold (Push-to-Talk)`, and `Smart Hybrid` (tap to toggle, hold >= 0.32s for push-to-talk).
  - Press `Esc` during active dictation to cancel and erase the partial typed segment.
  - Direct Unicode `SendInput` typing or clipboard `Ctrl+V` paste fallback.
  - **Smart Text-Box Detection** via Windows UI Automation: if no editable text field is focused, Tirava copies the recognized text to the clipboard and notifies you instead of firing stray keystrokes.
  - Anti-aliased floating pill indicator on the active monitor with configurable position (`Bottom`, `Top`, `Right`), pulsing indicator dot, and live equalizer bars.
- **Voice Commands and Spoken Punctuation**: Master toggle plus a persistent command manager (`%APPDATA%\Tirava\voice_commands.json`) preloaded with 42 default English and Persian commands (punctuation, line breaks, delete word, delete segment). Add, edit, filter, enable/disable, or reset commands directly from Settings.
- **Hands-Free Wake Phrase**: Optional background standby that listens for customizable trigger phrases (default: `hey tirava, بنویس`) and automatically starts dictation with configurable silence auto-stop (`2s`, `3s`, `5s`, or `Manual`).
- **System Audio Live Captions**: Captures system playback audio via WASAPI Loopback and displays real-time captions on a click-through, translucent floating subtitle bar with RTL/LTR support.
- **File and Multi-Core Batch Transcription**: Drag-and-drop or browse audio/video files (`WAV`, `MP3`, `FLAC`, `M4A`, `MP4`, `MKV`, `MOV`, `WEBM`, `AAC`, `WMA`, `OGG`) decoded via `miniaudio` and Windows Media Foundation. Batch mode transcribes multiple files in parallel across physical P-cores and exports sidecar `TXT`, `SRT`, `VTT`, or `TXT+SRT` files.
- **Built-in Models Manager**: Browse, search, download (WinHTTP + pure C99 gzip/CRC32 extraction), import local `.tzf` packs, switch, or delete from 38 language packs covering 75 languages, plus optional paragraph formatting (`tinypar.tpar`).
- **Windows Integration**: Single-instance enforcement, optional Run at Windows Startup (`HKCU\...\Run`), automatic system audio ducking or muting during recording, synthesized soft start/stop audio cues, searchable dictation history (last 50 entries with direct paste into the previous window), and live RAM/word-count indicators.
- **Hybrid CPU Optimization**: Detects hybrid topologies via `GetSystemCpuSetInformation`, pins worker threads to physical P-cores, and configures thread counts automatically.
- **Command-Line Interface (`tirava-cli.exe`)**: Scriptable live streaming, single-file transcription, device listing, CPU topology inspection, and model downloads.

### Quick Start

#### Option 1: Pre-built Release Binaries

1. Download `Tirava-v1.0.0-win-x64.zip` (or standalone `Tirava.exe`) from the [Releases](https://github.com/0xramin/Tirava/releases) page.
2. Extract the archive to a folder of your choice and run `Tirava.exe`.
3. Open the **Models** tab from the System Tray popover and download your preferred language pack (for example `fa` for Persian or `en-fa` for English and Persian).

#### Option 2: Build from Source

**Prerequisites:**

- Windows 10 or Windows 11 (x64)
- Visual Studio 2022 (with **Desktop development with C++** / MSVC x64 tools)
- Rust toolchain (`rustc` / `cargo`, `x86_64-pc-windows-msvc`, Rust 1.85+)
- `cmake` (3.20+), `ninja`, and `git`

```powershell
# 1. Fetch third-party dependencies (speech backend, miniaudio, yyjson, CUI)
.\scripts\setup-deps.ps1

# 2. Build the Rust static library, tirava_core, Tirava.exe, and tirava-cli.exe
.\scripts\build.ps1
# Optional: optimize specifically for the host CPU
# .\scripts\build.ps1 -Native

# 3. Download a model pack (default: fa + silero_vad.onnx)
.\scripts\fetch-models.ps1 -Model fa
# Optional bilingual pack and paragraph formatter:
# .\scripts\fetch-models.ps1 -Model en-fa -WithPara
```

### Usage

#### GUI Application

```powershell
# Start silently in the System Tray
.\build\Tirava.exe

# Start and open the popover immediately
.\build\Tirava.exe --show
```

Left-click the tray icon to toggle the popover (blue = ready, red = recording, amber = transcribing/downloading, teal = wake standby, gray = no model). Right-click the tray icon for quick actions (`Open/Hide`, `Start/Stop Recording`, `Wake Phrase`, `Quit Tirava`).

#### CLI Application

```powershell
# Inspect version, CPU topology, P-core count, and recommended threads
.\build\tirava-cli.exe --info

# List WASAPI capture devices
.\build\tirava-cli.exe --list-devices

# List or download language models
.\build\tirava-cli.exe --list-models
.\build\tirava-cli.exe --download en-fa

# Live microphone streaming (press Enter or Ctrl+C to flush and exit)
.\build\tirava-cli.exe --live --model models/fa.tzf --vad models/silero_vad.onnx --lang fa
# Lowest CPU usage (greedy decoding + low-cpu mode)
.\build\tirava-cli.exe --live --model models/fa.tzf --vad models/silero_vad.onnx --lang fa --beam 1 --low-cpu

# Transcribe an audio or video file
.\build\tirava-cli.exe --file path\to\media.mp4 --model models/fa.tzf --vad models/silero_vad.onnx --lang fa
```

### Configuration and Data Files

Tirava stores user configuration and persistent state under `%APPDATA%\Tirava\`:

- `settings.ini` — UTF-16 LE settings file (active model, theme, accent, surface style, hotkeys, dictation mode, wake phrases, audio ducking, pill position, CPU threads).
- `history.json` — Last 50 dictation history items.
- `voice_commands.json` — Editable voice commands and spoken punctuation rules.

Downloaded models are stored in the `models\` directory next to the executable (or selected from Settings).

### Project Structure

```text
Tirava/
├── CMakeLists.txt
├── LICENSE
├── README.md
├── include/
│   ├── tirava_dictation.h
│   ├── tirava_engine.h
│   ├── tirava_models.h
│   ├── tirava_sys.h
│   ├── tirava_tray.h
│   ├── tirava_types.h
│   └── tirava_win_extras.h
├── resources/
│   ├── tirava.ico
│   └── tirava.rc
├── scripts/
│   ├── build.ps1
│   ├── fetch-models.ps1
│   └── setup-deps.ps1
└── src/
    ├── tirava_app.c
    ├── tirava_audio.c
    ├── tirava_audio_mf.c
    ├── tirava_cli.c
    ├── tirava_dictation_win.c
    ├── tirava_engine.c
    ├── tirava_internal.h
    ├── tirava_json.c
    ├── tirava_models_win.c
    ├── tirava_ringbuf.h
    ├── tirava_sys_win.c
    ├── tirava_tray_win.c
    └── tirava_win_extras.c
```

### Acknowledgments

Tirava builds upon the following open-source projects:

- [`dkaraush/tinyasr`](https://github.com/dkaraush/tinyasr) — Quantized Zipformer speech recognition backend and language model packs.
- [`yappologistic/CUI`](https://github.com/yappologistic/CUI) — Lightweight native C99 UI toolkit with Lucide icons and OpenType RTL shaping.
- [`mackron/miniaudio`](https://github.com/mackron/miniaudio) — Single-header C audio capture (WASAPI / Loopback) and decoding library.
- [`ibireme/yyjson`](https://github.com/ibireme/yyjson) — High-performance zero-dependency C99 JSON library.

### License

Distributed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE) for full terms.

---

<a id="فارسی"></a>

<div dir="rtl">

## فارسی

### معرفی

**تیراوا (Tirava)** یک نرم‌افزار سبک، کاملاً آفلاین و مبتنی بر CPU برای تبدیل گفتار به متن، دیکته‌ی سراسری در ویندوز، زیرنویس زنده‌ی صدای سیستم و تبدیل فایل‌های صوتی و تصویری روی ویندوز ۱۰ و ۱۱ (۶۴ بیتی) است. این برنامه با زبان **C99 خالص** و بر پایه‌ی موتور پردازش آفلاین (`dkaraush/tinyasr`) و رابط گرافیکی بومی (`yappologistic/CUI`) پیاده‌سازی شده است و بدون نیاز به کارت گرافیک، اینترنت یا سرویس ابری اجرا می‌شود.

### ویژگی‌ها

- **رابط گرافیکی در System Tray (`Tirava.exe`)**: بدون شلوغ کردن نوار وظیفه یا فهرست Alt+Tab؛ دارای گوشه‌های گرد و سایه‌ی استاندارد چهارطرفه‌ی DWM در ویندوز ۱۱، قابلیت Pin، تم روشن و تاریک، ۸ پالت رنگی (`Blue`, `Violet`, `Green`, `Amber`, `Orange`, `Coral`, `Rose`, `Neutral`) و ۳ سبک سطح (`Standard`, `Tinted`, `Contrast`).
- **پشتیبانی بومی از فارسی و چیدمان راست‌به‌چپ (RTL)**: شکل‌دهی دقیق حروف فارسی و عربی با OpenType و نمایش صحیح متن‌های ترکیبی فارسی و انگلیسی.
- **دیکته‌ی سراسری در کل ویندوز**:
  - تعریف میان‌بر اصلی و زبان دوم (ترکیب‌های کیبورد یا دکمه‌های `Mouse4`، `Mouse5` و `MiddleClick`).
  - سه حالت عملکرد میان‌بر: `Toggle`، `Hold (Push-to-Talk)` و `Smart Hybrid` (ضربه‌ی کوتاه برای شروع/توقف و نگه داشتن بیش از ۰.۳۲ ثانیه برای حالت فشردنی).
  - لغو سریع ضبط فعال با کلید `Esc` و پاک کردن بخش تایپ‌شده.
  - تایپ مستقیم Unicode با `SendInput` یا جای‌گذاری از طریق کلیپ‌بورد (`Ctrl+V`).
  - **تشخیص هوشمند کادر متن** با Windows UI Automation: اگر مکان‌نما داخل فیلد متنی نباشد، متن شناسایی‌شده به‌صورت خودکار در کلیپ‌بورد کپی می‌شود و اعلان نمایش داده می‌شود.
  - نمایشگر شناور (Floating Pill) ضد‌پیکسلی روی مانیتور فعال با قابلیت تنظیم موقعیت (`Bottom`، `Top`، `Right`) و اکولایزر زنده.
- **فرمان‌های صوتی و علائم نگارشی گفتاری**: کلید فعال‌سازی کلی همراه با مدیریت کامل و ذخیره‌سازی پایدار (`%APPDATA%\Tirava\voice_commands.json`) شامل ۴۲ فرمان پیش‌فرض فارسی و انگلیسی (علائم نگارشی، خط جدید، حذف کلمه، حذف بخش). امکان افزودن، ویرایش، جستجو، فعال/غیرفعال کردن هر فرمان و بازنشانی از بخش تنظیمات.
- **عبارت بیدارباش بدون دست (Wake Phrase)**: گوش دادن در پس‌زمینه برای عبارت‌های دلخواه (پیش‌فرض: `hey tirava, بنویس`) و شروع خودکار دیکته با زمان توقف خودکار قابل تنظیم (`2s`، `3s`، `5s` یا `Manual`).
- **زیرنویس زنده‌ی صدای سیستم**: ضبط خروجی صوتی ویندوز با WASAPI Loopback و نمایش زیرنویس زنده روی نوار شفاف و click-through با پشتیبانی کامل از RTL/LTR.
- **تبدیل فایل و پردازش گروهی چند‌هسته‌ای (Batch)**: پشتیبانی از کشیدن و رها کردن یا انتخاب فایل‌های صوتی و تصویری (`WAV`, `MP3`, `FLAC`, `M4A`, `MP4`, `MKV`, `MOV`, `WEBM`, `AAC`, `WMA`, `OGG`) با دیکودر `miniaudio` و Windows Media Foundation. حالت گروهی فایل‌ها را به‌صورت موازی روی هسته‌های فیزیکی P-core پردازش کرده و خروجی `TXT`، `SRT`، `VTT` یا `TXT+SRT` ذخیره می‌کند.
- **مدیریت داخلی مدل‌ها و زبان‌ها**: جستجو، دانلود مستقیم (WinHTTP همراه با استخراج gzip/CRC32 با C99 خالص)، افزودن فایل محلی `.tzf`، جابه‌جایی و حذف میان ۳۸ بسته‌ی زبانی (پوشش ۷۵ زبان) به همراه افزونه‌ی اختیاری پاراگراف‌بندی (`tinypar.tpar`).
- **یکپارچه‌سازی با ویندوز**: اجرای تک‌نسخه‌ای (Single-Instance)، گزینه‌ی اجرا با شروع ویندوز (`HKCU\...\Run`)، کاهش یا قطع خودکار صدای سیستم هنگام ضبط، افکت صوتی ملایم شروع/پایان، تب تاریخچه (۵۰ مورد آخر با امکان جای‌گذاری مستقیم در پنجره‌ی قبلی) و نمایش زنده‌ی مصرف RAM و تعداد کلمات.
- **بهینه‌سازی برای CPUهای هیبریدی**: تشخیص توپولوژی پردازنده با `GetSystemCpuSetInformation`، اتصال پردازش به هسته‌های فیزیکی P-core و تنظیم خودکار تعداد رشته‌ها.
- **ابزار خط فرمان (`tirava-cli.exe`)**: امکان اجرای زنده، تبدیل فایل، فهرست دستگاه‌های صوتی، بررسی مشخصات CPU و دانلود مدل‌ها از ترمینال.

### شروع سریع

#### روش اول: استفاده از نسخه‌ی آماده‌ی Releases

۱. فایل `Tirava-v1.0.0-win-x64.zip` (یا فایل مستقل `Tirava.exe`) را از بخش [Releases](https://github.com/0xramin/Tirava/releases) دانلود کنید.
۲. آرشیو را استخراج کرده و `Tirava.exe` را اجرا کنید.
۳. از تب **Models** مدل زبانی دلخواه (مثلاً `fa` برای فارسی یا `en-fa` برای فارسی و انگلیسی) را دانلود و فعال کنید.

#### روش دوم: بیلد از سورس

**پیش‌نیازها:**

- ویندوز ۱۰ یا ۱۱ (نسخه‌ی x64)
- Visual Studio 2022 (به همراه ابزارهای **Desktop development with C++** / MSVC x64)
- ابزارهای Rust (`rustc` / `cargo` برای هدف `x86_64-pc-windows-msvc`، نسخه‌ی ۱.۸۵ به بالا)
- `cmake` (نسخه‌ی ۳.۲۰ به بالا)، `ninja` و `git`

</div>

```powershell
# 1. Fetch third-party dependencies
.\scripts\setup-deps.ps1

# 2. Build Rust static library, tirava_core, Tirava.exe, and tirava-cli.exe
.\scripts\build.ps1
# Optional: optimize specifically for the current CPU
# .\scripts\build.ps1 -Native

# 3. Download a model pack (default: fa + silero_vad.onnx)
.\scripts\fetch-models.ps1 -Model fa
# Optional bilingual pack and paragraph formatter:
# .\scripts\fetch-models.ps1 -Model en-fa -WithPara
```

<div dir="rtl">

### نحوه‌ی اجرا

#### برنامه‌ی گرافیکی

</div>

```powershell
# Start silently in the System Tray
.\build\Tirava.exe

# Start and open the popover immediately
.\build\Tirava.exe --show
```

<div dir="rtl">

با کلیک چپ روی آیکون System Tray پنجره‌ی برنامه باز یا بسته می‌شود (آبی: آماده، قرمز: در حال ضبط، نارنجی: در حال تبدیل/دانلود، فیروزه‌ای: منتظر عبارت بیدارباش، خاکستری: بدون مدل). کلیک راست منوی سریع (`Open/Hide`، `Start/Stop Recording`، `Wake Phrase`، `Quit Tirava`) را نمایش می‌دهد.

#### رابط خط فرمان (CLI)

</div>

```powershell
# Show version, CPU topology, P-core count, and recommended threads
.\build\tirava-cli.exe --info

# List WASAPI microphones
.\build\tirava-cli.exe --list-devices

# List or download models
.\build\tirava-cli.exe --list-models
.\build\tirava-cli.exe --download en-fa

# Live microphone streaming
.\build\tirava-cli.exe --live --model models/fa.tzf --vad models/silero_vad.onnx --lang fa

# Transcribe an audio or video file
.\build\tirava-cli.exe --file path\to\media.mp4 --model models/fa.tzf --vad models/silero_vad.onnx --lang fa
```

<div dir="rtl">

### مسیر تنظیمات و داده‌ها

تنظیمات و داده‌های کاربر در مسیر `%APPDATA%\Tirava\` ذخیره می‌شوند:

- `settings.ini`: تنظیمات با کدگذاری UTF-16 LE (مدل فعال، تم، پالت رنگی، سبک سطح، میان‌برها، حالت دیکته، عبارت بیدارباش، کاهش صدای سیستم، موقعیت نمایشگر شناور و تعداد رشته‌ها).
- `history.json`: ۵۰ مورد آخر تاریخچه‌ی دیکته.
- `voice_commands.json`: فهرست قابل ویرایش فرمان‌های صوتی و علائم نگارشی گفتاری.

فایل‌های مدل دانلودشده در پوشه‌ی `models\` در کنار فایل اجرایی قرار می‌گیرند.

### قدردانی از پروژه‌های متن‌باز

تیراوا با تکیه بر پروژه‌های زیر ساخته شده است:

- [`dkaraush/tinyasr`](https://github.com/dkaraush/tinyasr) — موتور تشخیص گفتار کوانتیزه‌شده و مدل‌های زبانی.
- [`yappologistic/CUI`](https://github.com/yappologistic/CUI) — کتابخانه‌ی رابط گرافیکی بومی C99 با آیکون‌های Lucide و پشتیبانی OpenType RTL.
- [`mackron/miniaudio`](https://github.com/mackron/miniaudio) — کتابخانه‌ی تک‌هدر C برای ضبط صوتی (WASAPI / Loopback) و دیکود فایل.
- [`ibireme/yyjson`](https://github.com/ibireme/yyjson) — پارسر سریع JSON نوشته‌شده به زبان C99 بدون وابستگی.

### مجوز

این پروژه تحت مجوز **GNU General Public License v3.0 (GPL-3.0)** منتشر شده است. جزئیات کامل در فایل [LICENSE](LICENSE) قرار دارد.

</div>
