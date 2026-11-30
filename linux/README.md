# Native Linux engine (feasibility test)

This directory builds the Shareaza engine as native Linux code, with no
Wine. The aim is a headless engine that serves the same web remote and
JSON API as the Windows build, so Shareaza-Qt can drive it unchanged.

The approach is to keep the engine's own code and swap out what is under it.
A small Win32/MFC/ATL compatibility layer (`compat/`) lets most engine files
compile unchanged. Changes to upstream files stay small and are guarded with
`_WIN32`, so Prev-I's fixes keep merging cleanly.

## Build and test

```bash
cmake -S linux -B build-linux -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang
cmake --build build-linux && ctest --test-dir build-linux
```

The engine needs **Clang**. MSVC parses templates late (it skips two-phase
lookup), and the engine relies on that in hundreds of places. Clang's
`-fdelayed-template-parsing -fms-extensions` behaves the same way, and GCC
has no equivalent.

Also needed: zlib, bzip2, libcurl, SQLite 3, OpenSSL 3.2 or later, libidn2
(with pkg-config) and the Boost headers. For pictures, audio, video and archives
(`media/`): libjpeg (libjpeg-turbo), libpng, giflib, libwebp, libtiff, FFmpeg
(libavformat, libavcodec, libavutil, libswscale) and libarchive. On Arch:
`pacman -S libjpeg-turbo libpng giflib libwebp libtiff ffmpeg libarchive`.
`rhash`, if installed, is used to cross-check the hashes; the `ffmpeg` program,
if installed, makes the audio and video samples for the media tests.

The build makes `shareaza-daemon`, the engine without windows. It runs until
Ctrl+C, SIGTERM or SIGHUP, then saves and stops:

```bash
build-linux/shareaza-daemon             # data: Schemas, Data, Remote, staged beside it
build-linux/shareaza-daemon --connect   # and connect now
```

The build stages the program folder's data beside the daemon as the Windows
installer lays it out (`Schemas`, `Data`, and `Remote` with the English pages);
`SHAREAZA_DATA_DIR` points it somewhere else.

It connects at start when `Connection.AutoConnect` is set (the default), except on
the first run, as on Windows. Settings are in `$XDG_CONFIG_HOME/shareaza/Shareaza.ini`,
and the engine's files in `$XDG_DATA_HOME/Shareaza`.

TLS against local servers (Python 3 and the `openssl` command; loopback only):

```bash
linux/tools/tls-local-test.sh
```

## What builds and passes

| Part | Source | Test |
|---|---|---|
| HashLib: SHA1, MD4, MD5, Tiger tree, eD2k | `HashLib/*.cpp`, portable C++ paths (no asm) | `test-hashlib`: published vectors; rhash comparisons from 1 byte to 29 MB; tree save/load; corrupt-block detection |
| Hash types | `Hashes/*` | (through the packet and settings tests) |
| Strings, Buffer, zlib wrapper | `Strings.cpp`, `Buffer.cpp`, `ZLibWarp.cpp`, `StdAfx.cpp` | |
| Packets | `Packet.cpp`; G2 wire format from `G2Packet.cpp` | `test-g2packet`: byte-exact encoding, UTF-8 strings (including non-BMP), 1/2/3-byte lengths, stream parsing, malformed input |
| Settings | `Settings.cpp` over an INI store in place of the registry | `test-settings`: defaults, folder creation, save, reload, clamping |
| COM object model | `ComObject.cpp`, `XML.cpp`, `XMLCOM.cpp`; `ShareazaOM.h` generated from `Shareaza.idl` | `test-com`: the engine's XML tree used only through its IDL interfaces (interface maps, QueryInterface between interface parts, COM identity, reference counts, BSTR, VARIANT, SAFEARRAY) |
| Compatibility layer | `compat/` | `test-compat`, `test-afx`: printf/scanf semantics, FormatMessage (CString's and `::FormatMessage` from a string), FoldString accent splitting, code pages, CString, MFC and ATL collections, exceptions, locks, events, threads, multi-object waits |
| Files and folders | `compat/` (Win32 file API) | `test-files`: file handles (64-bit seeks, short reads, positioned I/O, file times), moves and copies with progress and cancel, directory listing with Windows wildcards, change notifications (inotify), disk space, CTime in archives |
| Strings and file types | `Strings.cpp`, `engine/ShellIcons.cpp` | `test-strings`: IPv4/IPv6 address strings in Windows format, URL and UTF-8 helpers, lower-casing beyond ASCII, MIME types, list column sorting (addresses, sizes, counts, text) |
| Sockets | `compat/src/winsock.cpp` | `test-winsock`, over loopback: `WSAEventSelect` events (connect, accept, read, write, close, refused, reset), connecting before selecting, `WSAAccept` conditions, UDP, a reused descriptor, one-byte socket options, the asynchronous resolver and cancelling it |
| Searches, host browsing, private chat | `engine/SearchSessions.cpp`, `engine/BrowseSessions.cpp`, `engine/PrivateChats.cpp`, with `MatchObjects`, `QuerySearch`, `ManagedSearch`, `HostBrowser`, `ChatSession` | `test-sessions`, offline, against the whole engine: hits reach the right search, stop and "search more", the web remote's stop command, `Searches.dat` saved and loaded back, a browse taking files only while browsing, a chat's lines (by index) and user list |
| TLS | `engine/TlsLinux.cpp` (OpenSSL), with the shared `TlsVerify.cpp` | `tls-test`: Windows' own TlsTest suite, its offline tests in ctest and its local-server tests (`tools/tls-local-test.sh`: large bodies over IPv6, one-byte dribbles, abrupt close, close_notify, records split on send, a client certificate request, refusing before Accept, TLS 1.2 renegotiation refused, TLS 1.3 KeyUpdate). `test-tls`: a client against an OpenSSL server in memory, with a test authority as the only root: valid, expired, not yet valid, wrong name, untrusted, missing intermediate, IP addresses, wildcards, a weak key, a tampered record, garbage, an input flood, and the same verdict from a Validating handshake and `VerifyServerCertificate` |
| JSON API | `Remote.cpp` (`/remote/api/v1/`) | `test-resources`: status, a session needed, library folders added, shared, listed and removed by native and by `Z:\` paths, refused folders, files, settings by section, path settings, numbers, the read-only Remote section, a missing torrent, `Remote.LocalOnly` |
| Resources | `tools/rc2res.py` generates the string table and the HTML, XSL, GZIP and PNG resources from `Shareaza.rc`; `engine/ResourcesLinux.cpp` | `test-resources`: strings with quotes and line breaks, overrides, log messages by string ID; HTML, XSL and GZIP resources byte for byte (CRLF, as a Windows checkout); `LoadRichHTML` status lines and fields; the web remote over a socket pair: the about and "please share" pages, the login page from the staged `Remote` folder, a login with a non-ASCII password, a session cookie, the images and style sheets, logging out |
| Pictures | `media/MediaImage.cpp` (JPEG, PNG, GIF, BMP, WebP, TIFF), `engine/ImageFile.cpp` | `test-media`: each format both ways where there is an encoder, hand-made BMP (1, 8, 16, 24 and 32 bits, bit fields, top-down) and GIF (frame offsets, transparency) files, truncated JPEG with and without `bPartialOk`, size limits; every format cut at 400 lengths and with bytes flipped at random. `test-metadata`: `CImageFile` loading, scanning, `EnsureRGB`, `FitTo`, `Resample`, saving to memory and files |
| Audio and video | `media/MediaAV.cpp` (FFmpeg) | `test-media`, with samples from the `ffmpeg` program: MP3 tags and cover art, Ogg Opus stream tags, FLAC, an XVID AVI (FourCC, frame rate, length, a frame), H.264 in Matroska, files that are not media |
| Archives and documents | `media/MediaArchive.cpp` (libarchive), `engine/MetadataLinux.cpp` | `test-media`: ZIP, 7-Zip and tar.gz listings, encrypted ZIP entries, the 128-character lists, damaged and fake archives, ZIP members. `test-metadata`: the library builder on a real library folder (pictures, MP3, AVI, ZIP, `.docx`, `.odt`, a fake ZIP, text): metadata through the schemas, thumbnails through the thumbnail cache (SQLite), names that are not ASCII |
| The whole engine | every `shareaza/*.cpp` except the Windows-only files in `engine/windows-only.txt`, and `engine/*.cpp` | Links with no missing symbols. `shareaza-daemon` starts, runs and stops cleanly, and a second start reads back what the first saved |

All tests also pass under AddressSanitizer and UndefinedBehaviorSanitizer
(with `-fno-sanitize=alignment`; see below).

## On the real networks

`shareaza-daemon --connect`, the sanitizer build, with a throwaway profile (nothing shared, UPnP off) on 2026-11-29/30:

- **Gnutella2:** connects to hubs (23 hub sessions over four runs), searches return hits.
- **eDonkey:** logs in to servers (5 sessions; a low ID, as expected behind NAT without a forwarded port) and sends searches.
- **Discovery services:** queried over HTTP through libcurl.
- **TLS:** an HTTPS download (`https://www.gnu.org/licenses/gpl-3.0.txt`) completes through `CTlsClient`, with the certificate verified against the system roots. The file matches curl's byte for byte.
- **Web remote:** login, network, search, downloads and uploads pages, adding a download.
- **Shareaza-Qt:** with its templates (`engine/make-templates.py`) as the data folder's `Remote`, the GUI logs in and polls the search and network pages without errors.
- **Shutdown:** SIGTERM saves everything and stops cleanly. LeakSanitizer finds nothing.
- **Not exercised:** BitTorrent transfers and the DHT (no torrent was added), uploads to other peers, and inbound connections (firewalled).

What the runs found, all fixed:

- Searches without a schema (the remote's) crashed in `CQuerySearch::ToEDPacket` (see the NULL `this` decision).
- The search results' client and country columns read freed memory (see the CString decision).
- `GetRandomNum< INT_PTR >`, used to pick G2 hubs, divided by zero: the Linux build had no specialisation for 64-bit `long`.
- `General.Path`, the read-only data folder, was saved by the first run and then ignored `SHAREAZA_DATA_DIR`. Linux now sets it on every start.

## The JSON API (Shareaza-Qt)

The `remote-json-api` branch is merged: `/remote/api/v1/` (status, library folders and files, settings, torrent/open) and `Remote.LocalOnly`. On Linux:

- Paths in requests and replies are native (`/home/me/Music`), for folders, files, the download folders and the path settings (`…Path`). `status` says `"platform":"linux"`.
- A Wine-style `Z:\home\me\Music`, which a client written for Shareaza under Wine sends, is accepted too.
- Shareaza-Qt switches to native paths when `status` says `linux` (`EngineClient::setNativePaths`). Its `engine/test-api.py` passes all 27 checks against `shareaza-daemon`, including a torrent, with every network disabled.
- Shareaza-Qt installs and runs this engine itself: `engine/install-native.sh <this checkout>` builds `shareaza-daemon`, installs it with its data and Shareaza-Qt's templates, and configures both (`kind=native` in its `engine.ini`). The launcher then starts the daemon, and stops it with SIGTERM when the GUI closes.

## Layout

- `compat/include/windows.h`, `winsock2.h`, `tchar.h`, `intrin.h`: Win32 types with Windows widths, plus time, memory, code pages and `printf` semantics.
- `compat/src/winsock.cpp`: the Winsock event model, `WSAAccept` conditions and `WSAAsyncGetHostByName` (see Decisions).
- `compat/include/compat/`:
  - `cstring.h`: CString.
  - `afxcore.h`: MFC core (exceptions, locks, CList/CArray/CMap, CWinThread).
  - `handles.h`: waitable HANDLEs.
  - `afxfile.h`: CFile and a CArchive that is byte-compatible with MFC; CStdioFile, CMemFile, CFileFind.
  - `atlfile.h`: ATL's CAtlFile.
  - `atlcoll.h`: ATL collections.
  - `com.h`: minimal IUnknown, CComPtr, CAutoPtr, SEH shim.
  - `ole.h`: OLE Automation. Covers BSTR, VARIANT, SAFEARRAY and IDispatch; MFC's CCmdTarget interface maps (`BEGIN_INTERFACE_MAP`, `INTERFACE_PART`, `METHOD_PROLOGUE`); and ATL's CComBSTR, CComVariant and CComQIPtr.
  - `handles.h` also covers Win32 file handles (`CreateFile`, `ReadFile`, `SetFilePointer` and so on) over POSIX descriptors.
- `engine/ShareazaHost.*`: the headless `CShareazaApp`. On Linux, `Shareaza.h` includes this in place of the MFC application class.
- `engine/Registry.cpp`: `CRegistry` over `$XDG_CONFIG_HOME/shareaza/Shareaza.ini`.
- `engine/ResourcesLinux.*`, `tools/rc2res.py`: the resources rc.exe links into Shareaza.exe: `LoadString`, `LoadHTML`, `LoadRichHTML` and the web remote's files (see Decisions).
- `tools/idl2h.py`: generates `ShareazaOM.h` and the IIDs from `shareaza/Shareaza.idl` at build time (MIDL does this on Windows).
- `tools/syntax-check.py`: compiles every engine file against the layer and reports what stops the rest.
- `tools/guard.py`: wraps Windows-interface code in an upstream file in `#ifdef _WIN32`, the same way every time.
- `engine/ShellIcons.cpp`: the Linux version of an interface class that also carries engine data: MIME types, from the freedesktop MIME database.
- `media/`: pictures, audio, video and archives through native libraries, in plain C++ that never sees the compatibility layer (see Decisions).
- `engine/ImageFile.cpp`: `CImageFile` over `media/`, with Windows' own resampling and colour code and the same archive format.
- `engine/MetadataLinux.cpp`: the library builder's `ExtractProperties` and `ExtractPluginMetadata` over `media/`.
- `engine/SearchSessions.*`, `engine/BrowseSessions.*`, `engine/PrivateChats.*`: searches, host browses and private chats without windows (see Decisions).
- `engine/ShareazaHostFiles.cpp`, `engine/ShareazaHostMessages.cpp`: the file helpers from `Shareaza.cpp` (`OnRename`, `DeleteFileEx` with the freedesktop Trash, delayed deletes) and `PostMainWndMessage`.
- `engine/ShareazaHostRun.cpp`: starting, running and stopping the engine (the engine's part of `InitInstance`, the main window's timer and `ExitInstance`).
- `engine/HttpRequestCurl.cpp`: `CHttpRequest`'s transfer over libcurl.
- `engine/TlsPlatform.h`, `engine/TlsLinux.cpp`: the TLS names without Schannel, and `CTlsClient` and the certificate checks over OpenSSL (see Decisions).
- `tools/tls-local-test.sh`: TlsTest against the local servers in `TlsTest/`.
- `engine/RegExpLinux.cpp`, `engine/FileExecutorLinux.cpp`: the RegExp library, and what Linux does in place of opening files and virus scans.
- `engine/windows-only.txt`: the engine files the Linux build leaves out, read by CMake and `syntax-check.py`.
- `daemon/main.cpp`: `shareaza-daemon`.

## Decisions

- **Integer widths:** `DWORD`/`LONG` stay 32-bit, and `LONGLONG` is `long long`. Plain `long` is 64-bit on Linux, so it is the main bug class to watch (two found so far).
- **`wchar_t`:** 32-bit on Linux, so strings are UTF-32 in memory. CArchive still writes UTF-16LE with MFC's length prefixes, so `.dat` files are interchangeable with the Windows build. Code that indexes tables by character, or writes `sizeof(TCHAR)` bytes to the wire, needs checking (47 sites).
- **`printf`:** Windows `printf` semantics are kept (`%s` wide in wide formats, `%lu` 32-bit, `%I64u`); formats are translated for glibc.
- **Paths:** the engine keeps its `\` paths internally. The compatibility layer converts at the OS boundary: `\` becomes `/`, and a `\\?\` prefix is dropped. File names containing a backslash are therefore not supported.
- **Settings:** stored in an INI file, with sections and names that match the Windows registry.
- **SEH:** `__try`/`__except` become `try`/`catch(...)`. Hardware faults are no longer caught.
- **Out of memory:** `operator new` throws `std::bad_alloc`; on Windows it returns NULL.
- **The interface:** engine code that only shows something (dialogs, progress windows, list rows, colours) is wrapped in `#ifdef _WIN32`. Linux gets a no-op, a log message, or a "nobody to ask" answer. Engine logic that lived in a dialog moves into the engine: magnet links now come from `CShareazaURL::CreateMagnet`, and the chat data types from `ChatTypes.h`.
- **Searches, browses and chats without windows:** on Windows each lives in its window (`CSearchWnd`, `CBrowseHostWnd`, `CPrivateChatWnd`), which holds the results or the conversation. On Linux they live in headless objects with the same calls: `CSearchSession` in `SearchSessions`, `CBrowseSession` in `BrowseSessions`, `CPrivateChat` in `PrivateChats`. The engine headers name them after the windows on Linux (`typedef CSearchSession CSearchWnd`), so `CQuerySearch::OpenWindow`, `CHostBrowser` and `CChatSession` work unchanged. They follow the windows' logic: the same result limits, "search more", stop, the spam and adult filters for chat. `Network.cpp` hands query hits and pushed connections to them, and the web remote's search pages read them.
  - Searches are saved to `Data/Searches.dat` in the Windows format, so a Windows search history loads.
  - There is no search monitor or hit monitor; hits for no search are dropped.
  - A private chat opens as soon as it connects (Windows posts `WM_OPENCHAT` to the main window first).
  - An eDonkey captcha request arrives without its picture until images can be decoded.
  - Browses are not saved between runs (Windows saves the browse windows with their folder trees).
- **Logic moved out of interface classes:** list column sorting (`CLiveList::SortProc`) is now `CompareColumnText` in `Strings.cpp`. The download and upload list filters (`CDownloadsCtrl::IsFiltered`, `IsExpandable`, the `CUploadsCtrl` queue walks) are now in `CDownloads` and `CUploadQueues`, with their `DLF_`/`ULF_` masks. The search columns (`MATCH_COL_*`) are in `MatchObjects.h`, and the chat window messages in `ChatTypes.h`. The interface classes forward to them, so Windows behaves as before.
- **Interface messages:** `PostMainWndMessage` has no window to post to. With no hook installed (`theApp.m_fnPostMessage`), it frees heap payloads (a `new CString`, a `new CShareazaURL`, a path array) rather than leaking them.
- **Folder IDs:** shared folders keep their GUID in the extended attribute `user.shareaza.guid`. On Windows it's the NTFS stream `folder:Shareaza.GUID`.
- **Change notifications:** these use inotify, with a watch on every folder in the tree and on each new folder as it appears.
- **NULL `this`:** the engine calls members through NULL pointers that test `this == NULL` (`CXMLElement`, `CPacket`, `CBENode`, the transfers), which MSVC keeps. Clang folds those tests away when optimising, so the engine is built with `-fno-delete-null-pointer-checks`. UBSan still reports each such call.
- **CString to a pointer:** MSVC resolves `cond ? str : _T("")` to a pointer, while Clang makes a temporary CString and the pointer dangles. CString's conversion is marked `[[clang::lifetimebound]]`, so Clang warns at each such spot; the three it found are fixed with an explicit `(LPCTSTR)` or a local copy.
- **CString through varargs:** MSVC accepts a CString passed straight to `Format`/`Message` because its CString is a single pointer. Clang rejects it, so each one found becomes `(LPCTSTR)str`, which is also correct on Windows.
- **Sockets:** the engine's network threads sleep on a wakeup event and poll their sockets; Winsock sets the event when a selected socket has news (`WSAEventSelect`) and records what happened for `WSAEnumNetworkEvents`. One watcher thread does this with edge-triggered epoll: a new connection, data, room to write, a finished connect (with its error) and a hang-up become `FD_ACCEPT`, `FD_READ`, `FD_WRITE`, `FD_CONNECT` and `FD_CLOSE`. A connect started before its socket is selected still reports `FD_CONNECT`, and a closed descriptor's events never reach the socket that reuses its number. `WSAAccept` accepts, then asks the condition; a rejected caller is reset. `send` never raises SIGPIPE.
- **Name resolution:** `WSAAsyncGetHostByName` resolves on a worker thread and writes a `HOSTENT` into the caller's buffer, then "posts" `WM_WINSOCK`. `CNetwork` takes those messages itself on Linux. A cancelled request never touches the buffer again.
- **HTTP:** `CHttpRequest` (discovery services, trackers, web caches) uses libcurl in place of WinINet, keeping WinINet's behaviour where the engine depends on it: redirects followed, no caching, raw (not decoded) bodies, the content-length limit.
- **TLS:** `CTlsClient` runs one OpenSSL session over two memory BIOs, so its owner still moves every byte, as with Schannel. Every failure is reported as the Windows status code Schannel would give (`SEC_E_CERT_EXPIRED`, `SEC_E_WRONG_PRINCIPAL`, `SEC_E_UNTRUSTED_ROOT`...), so the certificate policy, the trust store, the prompts and the log messages are shared with Windows unchanged. Differences from Schannel:
  - The trusted roots are OpenSSL's default paths (the system CA bundle, or `SSL_CERT_FILE`/`SSL_CERT_DIR`).
  - Revocation is not checked: no CRL or OCSP fetches. Schannel's check fails soft, so the only case lost is a certificate its issuer revoked.
  - The protocol versions and ciphers are OpenSSL's defaults and the system crypto policy. Weak keys and digests are refused at OpenSSL's security level, as Windows' weak-crypto policy does.
  - A TLS 1.2 renegotiation request fails the session as on Windows, but OpenSSL first sends a `no_renegotiation` warning.
- **Windows services left out:** Windows Firewall checks, the Windows UPnP services (the bundled miniupnpc, tier 0, is used), AMSI virus scans (a new file counts as clean), Shell property and EXE/MSI version metadata, and the update checker (it offers Windows installers). Opening a file (`CFileExecutor`) is the interface's job; the engine opens nothing itself.
- **Libraries:** miniupnpc is built from the bundled 2.3.3 sources, as on Windows. SQLite comes from the system: the bundled copy is 3.20.1 (2017).
- **Folders:** the read-only data (`Schemas`, `Data`, `Remote`) is in `$SHAREAZA_DATA_DIR`, else next to the program, where the build stages it. The engine's own files are in `$XDG_DATA_HOME/Shareaza`, next to the incomplete downloads.
- **Code pages and host names:** `MultiByteToWideChar` decodes code pages other than UTF-8 and Windows-1252 with iconv (CHM files name theirs). `IdnToAscii` uses libidn2.
- **Resources:** `tools/rc2res.py` turns `Shareaza.rc` and `Res/Shareaza.rc2` into C++ at build time, as rc.exe links them into Shareaza.exe:
  - every string of the string table (MFC's own frame-window strings are left out);
  - the HTML, XSL and GZIP resources and the PNG images, and the main icon as the `.ico` the web remote serves as `/favicon.ico`. GZIP resources are made from the source files (Windows makes them with 7-Zip), so the engine's own code ungzips them. Text gets CRLF line ends, as a Windows checkout has: the first line of an HTML resource is the HTTP status line.
  - `LoadString` reads the table (strings set with `compat::SetResourceString` override it, as a skin's do); a string the table does not have is logged as `[message N]`. Translations from `Languages/` are not loaded: every string is English.
  - The `.rc` file is read as UTF-8, which is what it holds, though it declares code page 1252.
- **COM:** objects work in process through their C++ interfaces, with MFC's interface maps reproduced. There is no COM runtime or type library, so late-bound `IDispatch::Invoke` returns `E_NOTIMPL`, `CoCreateInstance` fails, and there are no COM plugins (native libraries stand in for the image and metadata ones; see below). `OLECHAR` is `wchar_t`, so BSTRs are UTF-32; they never leave the process.

- **Metadata and images without plugins:** Windows decodes pictures through ImageServices and COM image plugins, and reads metadata from its property system (`ExtractProperties`) and COM metadata plugins (`ExtractPluginMetadata`). Linux puts native libraries behind the same three places, so the rest of the engine (thumbnail cache, upload previews, eDonkey previews, chat CAPTCHAs, the library builder) is unchanged:
  - *Pictures* (ImageServices, GFLImageServices): JPEG, PNG, GIF (the first frame), BMP, WebP and TIFF, recognised by their first bytes. Pictures over 100 megapixels are scanned but not decoded.
  - *Audio and video pictures* (MediaImageServices): FFmpeg, the cover art if there is one, otherwise a frame a tenth of the way in.
  - *Properties* (the Windows property store): picture size and colours; audio tags, length, bit rate, sample rate and channels; video size, codec (the FourCC in AVI, as Windows shows it; the codec name elsewhere), frame rate and length. The built-in extractors (ID3, APE, OGG, AVI...) still run after it and merge in, as on Windows.
  - *Archives* (ZIPBuilder, 7ZipBuilder, RARBuilder): libarchive, listing ZIP, 7-Zip, RAR, tar, CAB, ISO and others the way the plugins do (files, folders, encryption, unpacked size). The ZIP comment is not read. A file that does not open as an archive gets no metadata but is not marked corrupt, where the plugins mark it.
  - *Documents* (DocumentReader): Office Open XML (`docProps/core.xml`, `app.xml`) and OpenDocument (`meta.xml`) properties, with DocumentReader's format names. The old binary Office formats (`.doc`, `.xls`, `.ppt`, OLE property sets) are not read.
  - Not ported: the media player, image viewer and visualisation plugins (they belong in the GUI), and the SWF, RatDVD, VirusTotal, ShortURL and search-export plugins.
  - `media/` is plain C++ with no Windows types, so the libraries' headers never meet the compatibility layer's macros. The engine side (`engine/ImageFile.cpp`, `engine/MetadataLinux.cpp`) converts paths and strings.

## Pre-existing upstream bugs found (worth fixing for Windows too)

- `HashLib/Utility.hpp`: missing `;` in `for_each_if` (MSVC never parsed it).
- `HashLib/ED2K.cpp`: `&pMD4[ 4 ]` binds a reference past the end.
- `HashLib/TigerTree.cpp`: unaligned `uint64` loads. Fine on x86, but undefined behaviour and a crash risk on ARM.
- `Hashes/CheckingPolicies.hpp`: default arguments call a member function, which is not valid C++.
- Missing `typename` keywords, include case mismatches, and backslashes in `#include` paths.
- `Shareaza.cpp`: `TimeFromString` rejects any field that is all zeros ("2002-04-30T08:00Z" fails on its minutes). The Linux version accepts them.
- `Hashes/ValidationPolicies.hpp`: calls a member of a dependent base class without `this->`.
- `Shareaza.rc`: two strings (`IDS_SEARCH_PANEL_INPUT_5`, `IDS_MEDIA_TITLE`) hold U+FFFD replacement characters, stored as UTF-8 under `#pragma code_page(1252)`, so Windows shows them as `ï¿½`.
- `Remote/*/commonHeader.htm` (all but the English pages): the banner is `./header_1.png`, which resolves to `/remote/header_1.png`, and the remote serves it only at `/header_1.png`.
- The web remote's images (`/remote/images/`) need a session cookie, and the login page links to its style sheet there, so the login page has no styles.

- `QuerySearch.cpp` `ToEDPacket` calls `m_pSchema->GetIndexedWords( m_pXML->GetFirstElement() )` with both NULL for a search without a schema; it works only through the `this == NULL` tests.
- `AlbumFolder.cpp` `AddFolder` kept a pointer into the `CString` that `GetContainedURI` returns. On Windows the copy shares its buffer with the schema's string, so it happens to stay valid.
- At debug log level, the web remote's login request is logged with the password in it.

Portability (Linux only, not Windows bugs):

- `SQLite.cpp` passed `CString` to SQLite's UTF-16 functions (`sqlite3_open16`, `prepare16`, `bind_text16`...). With 4-byte `wchar_t` the thumbnail cache opened a file named `\` in the current folder and every statement failed, so no thumbnail was ever stored. Fixed: Linux goes through SQLite's UTF-8 functions (`_WIN32`-guarded); the database itself is the same.
- `Remote.cpp`: the login hashed the password's `TCHAR` bytes, UTF-32 on Linux, so a `Remote.Password` set on Windows or by the settings page never matched. Fixed: Linux hashes the UTF-16 text (`_WIN32`-guarded).
- `DCClients.cpp` `CreateGUID` hashes a nick's `TCHAR` bytes, so a DC user's GUID differs between the two builds. It stays within the process.
- `EDPacket.cpp` reads an ED2K blob tag into a wide string sized for 2-byte characters. With 4-byte ones it fills the terminator slot; no bytes are lost, as `ReleaseBuffer` rewrites it, but the value means something else.

## Remaining work

All 151 engine files compile and the engine links. What is left:

1. **On the network:** BitTorrent transfers, the DHT and uploads (including preview requests from other peers) are not exercised yet (see above).
2. **Metadata:** the old binary Office formats, ZIP comments, and marking damaged archives as corrupt (see the metadata decision).
3. **Smaller gaps:** translated strings (`Languages/`), GeoIP country lookups, opening files from the web remote, and a Linux update check.
