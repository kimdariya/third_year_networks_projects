Змейка
---
Распределённая многопользовательская игра «Змейка» с сетевой архитектурой (роли `MASTER`, `DEPUTY`, `NORMAL`)

## Архитектура проекта
````
snakes/
├── CMakeLists.txt
├── README.md
├── proto/
│   └── snakes.proto
├── include/
│   ├── app/
│   │   ├── AppSettings.hpp
│   │   └── Application.hpp
│   ├── common/
│   │   ├── Clock.hpp
│   │   ├── Constants.hpp
│   │   └── Endpoint.hpp
│   ├── discovery/
│   │   └── GameCatalog.hpp
│   ├── model/
│   │   ├── Field.hpp
│   │   ├── GameConfig.hpp
│   │   ├── GameModel.hpp
│   │   ├── PathFinder.hpp
│   │   ├── Player.hpp
│   │   ├── Snake.hpp
│   │   └── Types.hpp
│   ├── net/
│   │   ├── Messenger.hpp
│   │   ├── MulticastListener.hpp
│   │   ├── Protocol.hpp
│   │   ├── Resolver.hpp
│   │   └── UdpSocket.hpp
│   ├── session/
│   │   ├── ClientSession.hpp
│   │   ├── MasterSession.hpp
│   │   └── Session.hpp
│   └── ui/
│       └── SdlUi.hpp
└── src/
├── main.cpp
├── app/
│   └── Application.cpp
├── model/
│   ├── GameModel.cpp
│   ├── PathFinder.cpp
│   └── Snake.cpp
├── net/
│   ├── Messenger.cpp
│   ├── MulticastListener.cpp
│   ├── Protocol.cpp
│   └── UdpSocket.cpp
├── session/
│   ├── ClientSession.cpp
│   └── MasterSession.cpp
└── ui/
└── SdlUi.cpp
````
### Сборка
```bash
rm -rf build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### Запустите приложение:
   ```bash
   ./build/snakes
   ```

### Аргументы командной строки

По умолчанию игра подключается к серверу `snakes.ippolitov.me:9193` для поиска игр и приглашения ботов. Вы можете переопределить адрес сервера с помощью флага `--server`:

```bash
./build/snakes --server 127.0.0.1:9193
```

---

## Управление

### Главное меню
* **`C`** — создать новую локальную игру (вы становитесь `MASTER`).
* **`J`** — перейти в лобби для поиска и подключения к существующим играм.
* **`S`** — создать игру через указанный сервер.
* **`N`** — изменить ник игрока.
* **`Q`** — выход из приложения.

### Лобби
* **`1` – `9`** — подключиться к выбранной игре из списка.
* **`P`** — переключить режим входа: игрок (`PLAYER`) или наблюдатель (`VIEWER`).
* **`Q`** — вернуться в главное меню.

### В игре
* **`W` / `A` / `S` / `D`** или **Стрелки** — управление направлением движения змейки.
* **`V`** — переключиться между режимом игрока и наблюдателя (`Playing` / `Viewing`).
* **`R`** — отправить запрос серверу на приглашение бота в текущую игру.
* **`T`** — включить / выключить режим **Path** (отображается индикатором `PATH [ON/OFF]` в нижней панели).
  * Отображает минимальный путь до ближайшего яблока (еды).
* **`X`** — покинуть текущую игровую сессию (при выходе `MASTER` управление автоматически передаётся `DEPUTY`).