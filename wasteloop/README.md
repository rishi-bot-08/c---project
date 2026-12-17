# WasteLoop — C++ backend + website

The website (HTML/CSS/JS) is served by a **C++17 web server**, and every piece of
business logic runs in C++: waste classification, collector routing, EcoPoints,
the one-pickup-per-day rule, rewards, WasteWatch and the voice-assistant intents.

```
wasteloop/
├── backend/
│   ├── main.cpp            <- the whole C++ server (routes + logic)
│   ├── httplib.h           <- cpp-httplib (single-header web server library, MIT licence)
│   └── CMakeLists.txt      <- optional, if you prefer CMake
├── frontend/
│   ├── index.html
│   ├── css/style.css
│   └── js/
│       ├── i18n.js         <- English / Tamil / Hindi dictionary
│       ├── voice.js        <- microphone input (Web Speech API)
│       ├── api.js          <- fetch() wrapper for the C++ API
│       └── app.js          <- rendering only; all logic is in C++
├── .vscode/tasks.json      <- Ctrl+Shift+B builds, "Run WasteLoop" runs
└── README.md
```

## 1. Install (once)
| What | Why | Check |
|---|---|---|
| **VS Code** | editor | `code --version` |
| **C++ compiler with C++17** | builds the server | `g++ --version` |
| VS Code extension **C/C++** (Microsoft) | IntelliSense | — |

* **Windows:** install MSYS2 (msys2.org), then in the MSYS2 terminal run
  `pacman -S mingw-w64-ucrt-x86_64-gcc` and add `C:\msys64\ucrt64\bin` to your PATH.
* **macOS:** `xcode-select --install`
* **Linux:** `sudo apt install build-essential`

No Node.js, Python, database or package manager is needed.

## 2. Build
Open the `wasteloop` folder in VS Code, press **Ctrl+Shift+B** (task "Build WasteLoop"), or in a terminal:

```bash
cd backend
# Linux / macOS
g++ -std=c++17 -O2 -pthread main.cpp -o wasteloop
# Windows (MSYS2 / MinGW)
g++ -std=c++17 -O2 -D_WIN32_WINNT=0x0A00 main.cpp -o wasteloop.exe -lws2_32
```
(The first build takes ~30-60 s because `httplib.h` is large.)

## 3. Run
```bash
cd backend
./wasteloop            # Windows: .\wasteloop.exe
```
Open **http://localhost:8080** in Chrome or Edge. Stop with Ctrl+C.
Other port: `PORT=9000 ./wasteloop`.  Custom frontend path: `./wasteloop /path/to/frontend`.

## API
| Method | Route | What it does |
|---|---|---|
| POST | `/api/pickup` | classifies 1..n waste types, assigns collectors, points stay **pending**; HTTP 429 `daily_limit` if already requested today |
| POST | `/api/confirm` | the collector confirms -> pending points are credited |
| POST | `/api/assistant` | voice/chat intents (pickup is pending + shares the daily limit) |
| GET  | `/api/rates` | EcoPoints for 1 kg of each waste type |
| GET  | `/api/rewards` / POST `/api/redeem` | reward store |
| POST | `/api/wastewatch` | anonymous report, +50 EcoPoints |
| GET  | `/api/dashboard` | points, counters, recent activity |
| POST | `/api/reset` | presenter tool: wipes the demo household (incl. the daily limit) |

## Demo notes
* State is **in memory**: restarting the server resets everything.
* "One pickup per day" is real (server date). After your first request, further requests are
  refused until tomorrow — to demo again, restart the server or run
  `curl -X POST http://localhost:8080/api/reset`.
* The collector ("third person") is simulated by the **Simulate confirmation** buttons — in the
  Request Pickup cards and inside the Voice Assistant chat.
