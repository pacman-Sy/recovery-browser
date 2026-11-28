# rbrowse

A small JavaScript-capable web browser that runs **inside Android custom recovery**
(OrangeFox / TWRP) on the raw framebuffer. No Android framework, no SurfaceFlinger,
no WebView. It is a static ARM binary plus a flashable zip, in the same spirit as
AROMA Filemanager: `update-binary` is the application.

```
recovery → update-binary (sh) → /tmp/rbrowse/rbrowse → /dev/graphics/fb0
                                                    → /dev/input/event*
                                                    → wifi (kernel, already up)
```

## What it does

- Fetches `http://` and `https://` (mbedTLS, CA bundle shipped)
- HTML parser → DOM → CSS subset → block/inline layout
- JavaScript via QuickJS with a DOM-lite binding layer
  (`document`, `querySelector`, `innerHTML`, `textContent`, `addEventListener`,
  `fetch`, `XMLHttpRequest`, `setTimeout`, `location`, `console`)
- Renders text (stb_truetype), backgrounds, borders, lists, images (PNG/JPEG/GIF/BMP)
- Touch: tap links, drag to scroll; address bar with an on-screen keyboard
- Physical keyboard via evdev
- Back / forward / reload history

## Controls

| Action | Input |
|---|---|
| Follow link | tap |
| Scroll | drag |
| Focus URL bar | tap the bar |
| Type | on-screen keyboard or hardware keys |
| Go | `go` key / Enter |
| Back / forward / reload | top-left buttons |
| Quit | Esc (hardware keyboard) |

The URL bar accepts `example.com` (scheme defaults to `http`); type the full
`https://` form for TLS sites.

## Build

Dependencies are fetched on first run (QuickJS-ng, mbedTLS, stb, CA bundle).

```sh
./build.sh                          # host binary (for --dump testing)
./build.sh --abi arm64-v8a          # needs aarch64-linux-musl-gcc
CROSS=aarch64-linux-gnu- ./build.sh --abi arm64-v8a
```

Static build, no runtime dependencies. Output: `build/<abi>/rbrowse`,
flashable zip: `build/rbrowse-recovery.zip`.

Headless check (no framebuffer needed):

```sh
./build/host/rbrowse --dump https://example.com
```

## Flash

```sh
adb push build/rbrowse-recovery.zip /sdcard/
# OrangeFox → Install → select zip → swipe
```

The launcher detects `arm64-v8a` / `armeabi-v7a`, extracts to `/tmp/rbrowse`,
runs the browser, and returns to recovery when it exits. It does **not** touch
`/system`, `/data`, or any partition.

Optional: set `RBROWSE_URL` before flashing to change the start page. The
launcher reads it from the environment, so the default is compiled in.

## Layout

```
src/rb.h        shared types + API
src/util.c      buffers, allocation
src/fb.c        /dev/fb0, 16/32bpp, double buffer
src/font.c      stb_truetype + glyph cache
src/input.c     evdev multitouch / keys
src/url.c       parse + relative resolution
src/net.c       DNS (raw UDP), TCP connect
src/tls.c       mbedTLS transport
src/http.c      HTTP/1.1, redirects, chunked
src/html.c      tokenizer + tree builder
src/css.c       selector matching + cascade
src/layout.c    block/inline flow → display list
src/render.c    display list → framebuffer
src/image.c     stb_image + URL cache
src/js.c        QuickJS + DOM bindings
src/ui.c        chrome, history, keyboard, event loop
src/main.c      args, --dump
```

## Limits

- CSS: tag / `.class` / `#id` / descendant selectors, common properties only.
  No flexbox, grid, floats, or media queries. Modern SPAs will render partially.
- JS: DOM-lite, not a full browser environment. No modules, no workers, no canvas.
- No gzip (sends `Accept-Encoding: identity`).
- 16 MB response cap, 64 MB JS heap.
- Framebuffer is taken over while running; recovery repaints on exit.
- `https` requires the shipped `cacert.pem`; without it the build falls back to
  no verification (the CA file is extracted with the assets, so keep it).

## License

MIT for this project. Vendored: QuickJS-ng (MIT), mbedTLS (Apache-2.0),
stb (public domain / MIT), Roboto (Apache-2.0).
