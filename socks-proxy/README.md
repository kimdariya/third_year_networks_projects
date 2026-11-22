# SOCKS5 Proxy

Однопоточный SOCKS5-прокси-сервер.  
Программа демонстрирует работу с неблокирующими сокетами и событийным циклом на `poll()` без дополнительных потоков.

---

## Структура

```
socks5_proxy/
├── CMakeLists.txt
├── Dockerfile
├── docker-compose.yml
├── README.md
├── include/
│   ├── Buffer.h          
│   ├── Connection.h      
│   ├── DnsResolver.h     
│   ├── Socks5Proxy.h     
│   └── UniqueFd.h        
└── src/
    ├── Connection.cpp
    ├── DnsResolver.cpp
    ├── Socks5Proxy.cpp
    └── main.cpp
```

---

## Сборка

```bash
cmake -S . -B build
cmake --build build
```

---

## Запуск

### Локально

```bash
./build/socks5_proxy 1080
```

Аргумент — порт, на котором прокси принимает входящие подключения.

Проверка:

```bash
curl --socks5-hostname 127.0.0.1:1080 http://example.com/
```

В браузере укажите SOCKS5-хост `127.0.0.1:1080` (с удалённым DNS).

### Docker

Только прокси:

```bash
docker compose up --build proxy
```

Прокси слушает `localhost:1080`. Проверка с хоста:

```bash
curl --socks5-hostname 127.0.0.1:1080 http://example.com/
```

Автотест (прокси + `curl` внутри compose, ожидает HTTP 200):

```bash
docker compose up --build --abort-on-container-exit test
```

В логе должно быть `HTTP 200` и `OK`.

Фоном:

```bash
docker compose up --build -d proxy
```

Остановка:

```bash
docker compose down
```

---

## Пример работы

```
$ ./build/socks5_proxy 1080

# в другом терминале:
$ curl -v --socks5-hostname 127.0.0.1:1080 http://example.com/
* Trying 127.0.0.1:1080...
* Connected to 127.0.0.1 port 1080
* SOCKS5 request granted
...
<!doctype html>
<html>
<head><title>Example Domain</title></head>
...
```