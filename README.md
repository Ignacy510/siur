# Projekt PSiR — Zespół Z11 (`2D Mesh` + `2D Vector Quantization`)

> **UWAGA DLA AGENTÓW AI I DEWELOPERÓW:**  
> **Nie uruchamiaj ani nie kompiluj tego projektu natywnie na Windows ani macOS.**  
> System wymaga środowiska **Linux** (w praktyce przedmiotowej maszyny wirtualnej VirtualBox **`iot`**) z zainstalowanym emulatorem **`EBSimUnoEthCurses`** oraz **`platformio`**.

---

## 1. Cel projektu (TL;DR)

System emuluje wieloprocesor z pamięcią rozproszoną (*message passing*) połączony statyczną siecią bezpośrednią **2D mesh (`W x H`)** i realizuje rozproszoną kwantyzację wektorową **2D Vector Quantization** wyłącznie na liczbach całkowitych (bez `float`/`double`).

Skład uruchomieniowy:
- **`linux/ine`** — proces linuksowy emulatora sieci połączeń (*Interconnection Network Emulator*). Emuluje **wyłącznie warstwę łącza (LIP)** nad UDP.
- **`linux/io_node`** — proces linuksowy węzła I/O z tekstowym menu operatora (`ALP_ADDR_IO = 0xFF`, połączony z `CPU(0,0)` port `4`).
- **`W * H` instancji `EBSimUnoEthCurses`** — niezależne emulatory Arduino UNO (ATmega328P) realizujące warstwę LIP, routing XY w warstwie ALP oraz obliczenia VQ.

Szczegółowa specyfikacja protokołów binarnych (`LIP`, `ALP`), routingu XY i architektury znajduje się w [DOCS.md](DOCS.md).

---

## 2. Wymagana maszyna i środowisko

### Docelowa maszyna
- **Maszyna wirtualna VirtualBox:** `iot` (Debian 64-bit, 4 GB RAM, 4 vCPU) — lub inny host Linux z identycznym zestawem narzędzi.
- **Typowe połączenie SSH z hosta:** `ssh -p 2222 student@127.0.0.1` (szczegóły dostępu opisane są w [DOCS.md](DOCS.md#71-maszyna-wirtualna-virtualbox-iot)).

### Wymagane narzędzia
- `gcc`, `make`, `bash`, `python3`
- `platformio` (np. `/usr/local/bin/platformio`)
- `EBSimUnoEthCurses` (np. `/usr/local/bin/EBSimUnoEthCurses`)

### Pre-flight check (pierwszy krok dla agenta)
Przed kompilacją lub testami uruchom poniższe sprawdzenie na docelowym środowisku:

```bash
for cmd in gcc make python3 platformio EBSimUnoEthCurses; do
    command -v "$cmd" >/dev/null && echo "OK: $cmd -> $(command -v "$cmd")" || echo "BRAK: $cmd"
done
```

Jeśli brakuje `EBSimUnoEthCurses` lub `platformio` (np. działasz lokalnie na Windowsie), **nie próbuj instalować emulatora ani stawiać obejść lokalnie** — połącz się przez SSH z VM `iot` i wykonuj kompilację oraz uruchomienie tam.

---

## 3. Pobranie i kompilacja

```bash
git clone https://github.com/Ignacy510/siur.git
cd siur
```

> **Uwaga przy ręcznym kopiowaniu plików z Windows** (np. przez `scp` lub folder współdzielony zamiast `git clone`): upewnij się, że skrypty mają uprawnienia wykonywalności (`chmod +x scripts/*.sh`) oraz końce linii `LF` (`.gitattributes` pilnuje tego automatycznie przy `git clone`).

Kompilacja całego projektu (domyślnie siatka `2x2`, INE pod `127.0.0.1:5000`, porty UDP CPU od `6000`):

```bash
./scripts/build_all.sh 2 2
# Ogólna składnia:
# ./scripts/build_all.sh [W] [H] [INE_IP] [INE_PORT] [BASE_CPU_PORT]
```

Wygenerowane artefakty:
- `linux/ine`, `linux/io_node` — binaria linuksowe,
- `build/cpu_node_0.hex` .. `build/cpu_node_<W*H-1>.hex` — firmware AVR z unikalnym `CPU_UDP_PORT` (`6000 + i`),
- `build/mesh.conf` — zapisana konfiguracja ostatniego buildu (`W`, `H`, `INE_IP`, `INE_PORT`, `BASE_CPU_PORT`).

---

## 4. Uruchomienie interaktywne (dla człowieka / demonstracji)

```bash
./scripts/run_demo.sh 2 2
```

Skrypt [scripts/run_demo.sh](scripts/run_demo.sh) uruchamia w tle proces `ine` oraz `W * H` instancji `EBSimUnoEthCurses` (każdą w osobnym katalogu `run/node_<i>` i własnym PTY), czeka na rejestrację wszystkich węzłów CPU, a następnie uruchamia `io_node` na pierwszym planie. Wyjście z `io_node` automatycznie zatrzymuje procesy w tle przez `trap`.

Przydatne komendy pomocnicze:
- **Podgląd logów hop-by-hop w drugim terminalu:**
  ```bash
  tail -f run/ine.log
  ```
- **Awaryjne / ręczne zatrzymanie wszystkich procesów:**
  ```bash
  ./scripts/stop_demo.sh
  ```

### Opcje menu `io_node`

| Opcja | Działanie |
|---|---|
| `1` | `[Demo 1]` Wysłanie pakietu testowego `ALP_PING` do wybranego CPU (`x y` lub `0xXY`) i odbiór `ALP_PONG` |
| `2` | `[Demo 2]` 2D VQ: ręczne podanie książki kodowej oraz punktu zapytania `(x, y)` |
| `3` | `[Demo 2]` 2D VQ: załadowanie przykładowej książki kodowej (`N=10`) i kwantyzacja podanego `(x, y)` |
| `4` | `[Demo 2]` 2D VQ: kwantyzacja kolejnego punktu `(x, y)` na bieżącej książce kodowej |
| `5` | Wyświetlenie adresów ALP i topologii siatki |
| `0` | Zamknięcie `io_node` |

---

## 5. Uruchamianie i testowanie automatyczne (dla agentów AI / tryb headless)

Ponieważ `io_node` domyślnie działa interaktywnie na pierwszym planie, agenci AI powinni uruchamiać infrastrukturę w trybie `NO_IO=1`, a następnie sterować `io_node` przez `stdin`:

```bash
# 1. Start INE + 4 emulatorów CPU w tle (czeka na "CPU: 4/4" w run/ine.log)
NO_IO=1 ./scripts/run_demo.sh 2 2

# 2. Przykładowy przebieg testowy (PING -> preset N=10 -> 3 zapytania -> wyjście)
printf '1\n1 1\n-\n3\n3 3\n4\n18 6\n4\n-55 -48\n0\n' | ./linux/io_node 127.0.0.1 5000 5099

# 3. Obowiązkowe sprzątanie procesów po testach
./scripts/stop_demo.sh
```

### Oczekiwane wyniki dla powyższego testu referencyjnego (`2x2`, preset `N=10`)
1. **`PING` do `CPU(1,1)` (`0x11`):**
   - `io_node` odbiera `ALP_PONG` z tekstem `HELLO_PSIR_Z11`.
   - W `run/ine.log` pojawiają się wpisy `[HOP]` zgodne z routingiem XY:
     - tam: `IO(0xFF) -> CPU(0,0) -> CPU(1,0) -> CPU(1,1)`,
     - powrót: `CPU(1,1) -> CPU(0,1) -> CPU(0,0) -> IO(0xFF)`.
2. **Zapytanie `(3, 3)`:** remis między `[8]=(3,4)` i `[9]=(4,3)` → wygrywa mniejszy globalny indeks **`8`**, `dist^2 = 1`.
3. **Zapytanie `(18, 6)`:** wygrywa indeks **`3`** (`(20,5)`), `dist^2 = 5`.
4. **Zapytanie `(-55, -48)`:** wygrywa indeks **`7`** (`(-50,-50)`), `dist^2 = 29`.

### Gdzie szukać logów przy debugowaniu
- **`run/ine.log`** — rejestracje węzłów (`CPU: k/N`), przeskoki `[HOP]`, logi `[LOG]` z węzłów, odrzucenia `[DROP]` oraz podsumowanie metryk przy zamknięciu INE.
- **`run/node_<k>/emu.log`** — wyjście konsoli konkretnej instancji emulatora `EBSimUnoEthCurses` dla węzła `k`.

---

## 6. Mapa repozytorium

| Ścieżka | Zawartość |
|---|---|
| [common/](common/) | Wspólne definicje protokołów i serializacji Big-Endian ([proto_lip.h](common/proto_lip.h), [proto_alp.h](common/proto_alp.h)) |
| [linux/](linux/) | Emulator sieci połączeń [ine.c](linux/ine.c), węzeł I/O [io_node.c](linux/io_node.c), warstwa LIP/ALP na Linuksa oraz [Makefile](linux/Makefile) |
| [arduino/](arduino/) | Firmware węzła CPU dla AVR ([main.cpp](arduino/src/main.cpp), [lip_avr.cpp](arduino/src/lip_avr.cpp), [alp_avr.cpp](arduino/src/alp_avr.cpp), [vq_app.cpp](arduino/src/vq_app.cpp)), konfiguracja [platformio.ini](arduino/platformio.ini), plik `emulino.eeprom` oraz biblioteka `ZsutEthernet` |
| [scripts/](scripts/) | Automatyzacja buildu i uruchomienia: [build_all.sh](scripts/build_all.sh), [run_demo.sh](scripts/run_demo.sh), [stop_demo.sh](scripts/stop_demo.sh) |
| [DOCS.md](DOCS.md) | Pełna dokumentacja techniczna (formaty ramek, interfejsy warstwowe, budżet pamięci, opis kodu) |
| [context/](context/) | Materiały referencyjne z przedmiotu (treść projektu, instrukcje laboratoriów, slajdy z wykładów, alokacja zespołów) — tylko kontekst, niekompilowane |

---

## 7. Krytyczne ograniczenia i pułapki (przeczytaj przed edycją kodu)

1. **Wymagania uruchomieniowe `EBSimUnoEthCurses`:**
   - Emulator wymaga obecności **obu** plików `emulino.eeprom` i `infile.txt` w katalogu roboczym, w którym startuje (inaczej kończy błędem `infile.txt is not accessable!`). **Nie usuwaj [arduino/emulino.eeprom](arduino/emulino.eeprom).**
   - Jako aplikacja `ncurses` wymaga własnego pseudoterminala (**PTY**) z ciągłym odczytem wyjścia — zapewnia to wbudowany wrapper `python3` (`pty.fork()`) w [scripts/run_demo.sh](scripts/run_demo.sh).
2. **Specyfika biblioteki `ZsutEthernetUDP` w emulatorze:**
   - `write()` i `endPacket()` zawsze zwracają `0` — nie traktuj `0` jako błędu transmisji.
   - Nie używaj `Udp.flush()` — nadmiarowe bajty doczytuj pętlą `while (Udp.parsePacket() > 0) Udp.read();`.
   - Do pomiaru czasu na AVR używaj `ZsutMillis()` zamiast `millis()`.
3. **1-slotowy bufor odbiorczy UDP w emulatorze:**
   - Nie usuwaj kolejek *stop-and-wait* po stronie `linux/ine.c` (maks. 1 ramka w locie do węzła) ani 2-slotowego bufora kołowego z wstrzymaniem `ACK` w `arduino/src/lip_avr.cpp`.
4. **Limity sprzętowe ATmega328P i arytmetyka VQ:**
   - Pamięć: 2 KB SRAM (obecnie ok. 808 B / 39.5%) i 32 KB Flash (ok. 7680 B / 23.8%).
   - Brak `float`/`double`; współrzędne są ograniczone do `[-16383, 16383]` (gwarantuje brak przepełnienia `int32_t`/`uint32_t` przy $d^2 = (x_i - q_x)^2 + (y_i - q_y)^2$); limit lokalnej książki na węzeł wynosi `ALP_VQ_MAX_LOCAL_VECTORS = 32`.
5. **Ścisła separacja warstw (`INE` vs `ALP`):**
   - `linux/ine.c` emuluje wyłącznie warstwę łącza (LIP) i mapuje `(src_node, src_port) -> (dst_node, dst_port)` — **nie wolno** umieszczać w nim logiki routingu ALP. Routing XY realizują węzły przez `alp_route_next_port()` w [common/proto_alp.h](common/proto_alp.h).
6. **Tymczasowa modyfikacja `arduino/src/node_config.h` podczas buildu:**
   - `scripts/build_all.sh` nadpisuje [arduino/src/node_config.h](arduino/src/node_config.h) w pętli dla kolejnych portów `6000 + i`, a na końcu przywraca wersję domyślną. Jeśli build zostanie przerwany w trakcie, sprawdź `git status` / `git diff` przed commitem.
7. **Limity topologii i domyślne porty UDP:**
   - Siatka musi spełniać `1 <= W, H <= 14` oraz `W * H <= 64`.
   - Domyślne porty UDP: `5000` (`ine`), `5099` (`io_node`), `6000..6000+W*H-1` (węzły CPU).
