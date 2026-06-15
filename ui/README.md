# mango-ui

Companion UI daemon for [mango-lua](../). Phase 4a is a socket-only stub: it
answers `hello` and `ping` and returns `code=-1 "not implemented"` for every
other request kind. Widget rendering (menu/toast/hud/form) arrives in Phase 4b.

## Build & run

```
cd ui
cargo build --release --bin mango-ui
./target/release/mango-ui
```

You should see:

```
mango-ui: listening on /run/user/1000/mango-ui.sock
```

## Smoke test with socat

```
socat - UNIX-CONNECT:$XDG_RUNTIME_DIR/mango-ui.sock
{"id":0,"kind":"hello","version":1}
{"id":1,"kind":"ping"}
{"id":2,"kind":"menu","params":{}}
```

Expected responses (one per line, NDJSON):

```
{"id":0,"result":{"supported":["hello","ping"],"version":1}}
{"event":"ready","data":{"pid":12345,"version":1}}
{"id":1,"result":{"pong":true}}
{"id":2,"error":{"code":-1,"message":"not implemented: menu"}}
```

## Socket location

`$XDG_RUNTIME_DIR/mango-ui.sock`, mode 0700. The daemon refuses to start if
`XDG_RUNTIME_DIR` is unset (i.e. outside a user session).
