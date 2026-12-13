# Przewodnik do obrony projektu PSiR — Zespół Z11 (`2D Mesh` + `2D VQ`)

Ten plik tłumaczy **po ludzku**, o co w tym projekcie chodzi, co dokładnie robi każda część odchudzonego kodu oraz **kto z zespołu uczy się którego kawałka** przed obroną ustną.

**Skład zespołu:** Szymon Prusaczyk, Sebastian Olek, Ignacy Kopka.

---

## 1. O co w ogóle chodzi w projekcie („po ludzku”)

Wyobraźcie sobie, że budujecie **mały komputer złożony z wielu procesorów (Arduino)** połączonych w **kratkę (siatkę 2D mesh)**, np. 2x2 albo 3x2:

```text
  [I/O Node (Linux)]   <-- tu siedzi człowiek i wpisuje liczby w menu
          | (port 0 <-> port 4)
   [CPU(0,0)] ---- [CPU(1,0)]
       |               |
   [CPU(0,1)] ---- [CPU(1,1)]
```

Ponieważ każdy procesor jest oddzielnym programem z własną pamięcią (**pamięć rozproszona / *message passing***), nie mają wspólnego RAM-u i muszą rozmawiać **wiadomościami**:

1. **Dlaczego istnieje program `INE` (`linux/ine.c`)?**
   W prawdziwym sprzęcie procesory są połączone fizycznymi kablami (pin do pinu). W naszym laboratorium procesory to niezależne emulatory `EBSimUnoEthCurses`, które potrafią wysyłać tylko pakiety **UDP** po sieci.
   `INE` (*Interconnection Network Emulator*) udaje te fizyczne kable:
   - Na starcie zbiera rejestrację wszystkich `CPU` oraz `I/O` i mówi każdemu, gdzie leży w kratce (np. `0x10` to `(x=1, y=0)`).
   - Podczas pracy **NIE patrzy na adres docelowy paczki!** Patrzy wyłącznie: *„kto wysłał i z którego portu?”* (np. `CPU(0,0)` wysłał na port `1` = Wschód), sprawdza w tabelce sąsiadów i przesyła ramkę na port `3` = Zachód węzła `CPU(1,0)`.
   - To jest **bardzo ważne pytanie na obronie**: *INE emuluje wyłącznie warstwę łącza (LIP) i nie robi routingu ALP!*

2. **Czym różni się `LIP` od `ALP`?**
   - **`LIP` (Link Protocol — warstwa łącza, 3 bajty nagłówka):**
     Działa **tylko na jednym skoku** (węzeł $\leftrightarrow$ INE $\leftrightarrow$ sąsiad). Mówi: *„wyślij to moim portem nr 1 (np. na Wschód) i potwierdź przez ACK, bo UDP potrafi zgubić datagram”*.
   - **`ALP` (Application Layer Protocol — warstwa sieciowo-aplikacyjna, 4 bajty nagłówka):**
     Działa **od nadawcy do końcowego odbiorcy** (np. `I/O 0xFF` $\to$ `CPU(1,1) 0x11`). Zawiera adres źródła, adres celu, typ wiadomości i dane. Każdy pośredni `CPU`, który dostanie taki pakiet, uruchamia prosty **routing XY**:
     - najpierw idzie w lewo/prawo po osi `X`, aż `mx == dx`,
     - potem w górę/dół po osi `Y`, aż `my == dy`,
     - gdy `my_addr == dst_addr`, oddaje pakiet wyżej do aplikacji.

3. **Co liczymy (zadanie obliczeniowe: 2D Vector Quantization)?**
   Mamy **książkę kodową** — listę $N$ punktów 2D $(x_i, y_i)$, oraz punkt zapytania $(q_x, q_y)$. Trzeba znaleźć indeks $i$ punktu leżącego **najbliżej** $(q_x, q_y)$.
   - Prowadzący zabronił używać `float`/`double` (wymóg: tylko liczby całkowite).
   - Zamiast pierwiastka $\sqrt{\Delta x^2 + \Delta y^2}$ liczymy kwadrat odległości $d^2 = (x_i - q_x)^2 + (y_i - q_y)^2$ — kolejność wyników jest identyczna, a unikamy ułamków.
   - Zakres współrzędnych to `[-16383, 16383]`, bo wtedy $(32766)^2 + (32766)^2 = 2\,147\,221\,512$, co bezpiecznie mieści się w `uint32_t` i `int32_t` bez przepełnienia!
   - Węzeł `I/O` dzieli książkę równo na wszystkie $P = W \cdot H$ procesorów `CPU`, potem wysyła punkt $(q_x, q_y)$ do wszystkich, każdy `CPU` znajduje swoje lokalne minimum i odsyła wynik do `I/O`, a `I/O` wybiera zwycięzcę globalnego (przy remisie wygrywa mniejszy indeks).

---

## 2. Co robi każdy plik po odchudzeniu i jak leci pakiet

### Ścieżka pakietu (na przykładzie `PING` z `I/O` do `CPU(1,1)` w siatce `2x2`)
1. Użytkownik w `linux/io_node.c` wybiera `1` i wpisuje `0x11`.
2. `alp_send(0x11, ALP_MSG_PING, ...)` w `linux/alp_linux.c` dokleja 4-bajtowy nagłówek ALP (`src=0xFF, dst=0x11, type=1, len=2`), pyta `alp_route_next_port(0xFF, 0x11)` $\to$ dostaje port `0`, i wywołuje `lip_send_data(0, pkt, 6)`.
3. `lip_send_reliable()` w `linux/lip_linux.c` dokleja 3-bajtowy nagłówek LIP (`type=DATA, port=0, seq=k, len=6`), wysyła UDP do `INE` i czeka max `350 ms` na `LIP_TYPE_ACK` (jak nie ma ACK, ponawia).
4. `INE` (`linux/ine.c`) odbiera ramkę, odsyła `ACK` do `I/O`, widzi że `I/O` wysłało na `port 0` $\to$ `resolve_link()` mówi: *„połączone z `CPU(0,0)` port `4`”*. `INE` wypisuje `[HOP #1]` i wrzuca ramkę do kolejki nadawczej `CPU(0,0)`.
5. `CPU(0,0)` w `loop()` (`arduino/src/main.cpp`) woła `alp_avr_poll()`. `lip_avr_recv_data()` odbiera ramkę i odsyła `ACK` do `INE`. `alp_avr_poll()` sprawdza `alp_route_next_port(0x00, 0x11)` $\to$ dostaje port `1` (Wschód, bo `dx=1 > mx=0`), więc bez wchodzenia do aplikacji odsyła pakiet przez `lip_avr_send_data(1, ...)`.
6. Przez `INE` (`[HOP #2]`) pakiet trafia do `CPU(1,0)` (port `3`), który wysyła go na port `2` (Południe) do `CPU(1,1)` (`[HOP #3]`).
7. `CPU(1,1)` widzi `alp_route_next_port(0x11, 0x11) == LIP_PORT_NONE` $\to$ `alp_avr_poll()` zwraca `1` do `main.cpp`, który odpala `vq_app_handle()`, loguje `RX PING ...` do `INE` i odsyła `ALP_MSG_PONG` z powrotem do `0xFF` (trasą `(1,1) -> (0,1) -> (0,0) -> IO`).

### Najważniejsze mechanizmy „dlaczego tak jest” (często padają na obronie)
- **Dlaczego w `INE` jest kolejka `q[TX_Q_CAP]` (stop-and-wait, max 1 ramka w locie do węzła)?**
  Emulator `EBSimUnoEthCurses` ma w środku tylko **1-slotowy bufor odbiorczy UDP**. Gdyby `INE` wysłało do tego samego Arduino dwa pakiety naraz, drugi nadpisałby pierwszy i zginął. Dlatego `INE` wysyła następną ramkę z kolejki dopiero wtedy, gdy Arduino potwierdzi poprzednią przez `LIP_TYPE_ACK`.
- **Dlaczego w `lip_avr.cpp` jest 2-slotowy bufor `g_rx_ring` i wstrzymywanie ACK?**
  Kiedy Arduino samo coś wysyła i czeka na swój `ACK` od `INE`, w międzyczasie może dostać inną ramkę `DATA` od `INE`. Zapisuje ją do małego 2-slotowego bufora kołowego i odsyła `ACK`. Jeśli oba sloty są zajęte, **celowo nie odsyła ACK**, żeby `INE` spokojnie powtórzyło ramkę po `350 ms`.
- **Dlaczego na Arduino nie używamy `millis()`, `Udp.flush()` i nie sprawdzamy błędu `Udp.write() == 0`?**
  To znane ograniczenia emulatora `EBSimUnoEthCurses` (opisane w instrukcji Lab 2): `millis()` jest niedokładne (używamy `ZsutMillis()`), `Udp.write()` i `endPacket()` zawsze zwracają `0`, a zamiast `Udp.flush()` doczytujemy nadmiarowe bajty pętlą `while (Udp.parsePacket() > 0) (void)Udp.read();`.
- **Dlaczego jest osobny pakiet `ALP_MSG_VQ_ACK` przy wgrywaniu książki kodowej?**
  Żeby `I/O` przy wgrywaniu książki nie zasypało kolejki węzła `CPU(0,0)` wszystkimi pakietami naraz — po wysłaniu paczki `VQ_DATA` (1 pakiet na każde CPU, maks. 14 wektorów = `59 B`) docelowe CPU odsyła pusty `VQ_ACK`, zanim `I/O` przejdzie do kolejnego procesora.

---

## 3. Podział na 3 osoby — kto uczy się której sekcji kodu

Każda osoba ma swoją spójną część o podobnej objętości (~380–555 linii czystego kodu) + dokładną listę plików i funkcji do opanowania:

### Osoba 1: Szymon Prusaczyk — *Warstwa łącza (`LIP`), emulator sieci (`INE`) i skrypty uruchomieniowe*
**Pliki do opanowania:**
1. [common/proto_lip.h](common/proto_lip.h) (112 linii, 73 SLOC)
2. [linux/ine.c](linux/ine.c) (406 linii, 350 SLOC)
3. [scripts/build_all.sh](scripts/build_all.sh), [scripts/run_demo.sh](scripts/run_demo.sh), [scripts/stop_demo.sh](scripts/stop_demo.sh) (157 linii łącznie)

**Co musisz umieć wytłumaczyć linia po linii:**
- Format **3-bajtowego nagłówka LIP**: bajt 0 to 4-bitowy `Type` (`REG/CONFIG/DATA/LOG/ACK`) + 4-bitowy `Port` (`0..4` lub `0xF`), bajt 1 to `Seq`, bajt 2 to `PayloadLen` (`0..64`). Funkcje `lip_pack_hdr()` / `lip_unpack_hdr()` oraz `put_u16_be` / `get_u16_be` itd. (konwersja na Big-Endian, bo AVR i x86 są little-endian, a protokół sieciowy musi być niezależny od platformy).
- Jak działa `INE` w pętli `select()` (timeout `20 ms`, żeby co chwilę sprawdzać `check_retransmissions()`).
- Faza setup w `handle_reg()` i `start_mesh_if_ready()`: rejestracja `W*H` węzłów CPU (w kolejności wierszowej `x = k % W, y = k / W`) + 1 węzła I/O, przydział adresów `ALP_MAKE_ADDR(x, y)`, rozesłanie `LIP_TYPE_CONFIG` `[W, H, alp_addr]`.
- Emulacja kabli w `resolve_link()`: mapa `(src_idx, src_port) -> (dst_idx, dst_port)` za pomocą tablic przesunięć `dx[4]`, `dy[4]` i wzoru `(src_port + 2) % 4` (`0<->2` Północ-Południe, `1<->3` Wschód-Zachód, oraz `IO:p0 <-> CPU(0,0):p4`). Zliczanie globalnych statystyk `g_total_frames` i średniej długości `avg`.
- Kolejka stop-and-wait (`tx_enqueue`, `tx_pump`, `tx_pop_and_pump`, `transmit_head`) i dlaczego `TX_Q_CAP = 64` chroni 1-slotowy bufor emulatora.
- Po co w `scripts/build_all.sh` funkcja `write_cfg` podmienia `node_config.h` (każdy AVR dostaje własny port `6000 + i`) i dlaczego w `scripts/run_demo.sh` jest mały wrapper w Pythonie (`pty.fork()` — bo `EBSimUnoEthCurses` to program `ncurses` i bez własnego pseudoterminala PTY z odbiorem wyjścia natychmiast się zawiesza/wyłącza).

---

### Osoba 2: Sebastian Olek — *Protokół `ALP`, routing XY oraz firmware `CPU node` na AVR*
**Pliki do opanowania:**
1. [common/proto_alp.h](common/proto_alp.h) (147 linii, 96 SLOC)
2. [arduino/src/node_config.h](arduino/src/node_config.h) i [arduino/src/main.cpp](arduino/src/main.cpp) (40 linii łącznie, 34 SLOC)
3. [arduino/src/lip_avr.h](arduino/src/lip_avr.h) + [arduino/src/lip_avr.cpp](arduino/src/lip_avr.cpp) (218 linii łącznie, 175 SLOC)
4. [arduino/src/alp_avr.h](arduino/src/alp_avr.h) + [arduino/src/alp_avr.cpp](arduino/src/alp_avr.cpp) (101 linii łącznie, 74 SLOC)

**Co musisz umieć wytłumaczyć linia po linii:**
- Adresacja 1-bajtowa ALP: `((x & 0x0F) << 4) | (y & 0x0F)` (np. `(2,1)` to `0x21`), skąd `ALP_ADDR_IO = 0xFF` (nie koliduje przy `W, H <= 14`). Format **4-bajtowego nagłówka ALP** (`SrcAddr`, `DstAddr`, `MsgType`, `PayloadLen`) i jego pakowanie (`alp_pack_hdr`, `alp_unpack_hdr`).
- Algorytm **routingu XY** w `alp_route_next_port(my_addr, dst_addr)`: obsługa I/O (`0xFF -> port 0`, powrót do `0xFF` najpierw na Zachód do `x=0`, potem na Północ do `y=0`, a z `(0,0)` na `LIP_PORT_IO = 4`), oraz między CPU (najpierw porównanie `dx` z `mx`, potem `dy` z `my`). Dlaczego jest bezpętlowy i zawsze znajduje najkrótszą ścieżkę Manhattan.
- Jak działa warstwa LIP na Arduino (`lip_avr.cpp`):
  - `lip_avr_init()` ustawia unikalny MAC z portu i wywołuje `ZsutEthernet.begin(mac)` oraz `Udp.begin(local_port)`.
  - `lip_avr_register()` ponawia `LIP_TYPE_REG` aż do `ACK`, potem czeka na `LIP_TYPE_CONFIG`.
  - `lip_send_reliable()` wysyła ramkę i kręci się w pętli `ZsutMillis()` przez `400 ms` czekając na `LIP_TYPE_ACK` o pasującym `seq` (max `12` prób).
  - `poll_one_udp()` czyta `Udp.parsePacket()`, doczytuje resztę datagramu pętlą `Udp.read()` (zamiast zepsutego `Udp.flush()`), odróżnia `ACK`, `CONFIG` i `DATA`, wykrywa duplikaty (`g_last_rx_seq`) i wpycha `DATA` do 2-slotowego `g_rx_ring` (a gdy pełny — nie wysyła `ACK`!).
- Jak działa warstwa ALP na Arduino (`alp_avr.cpp`): `alp_avr_poll()` jeśli `next_port == LIP_PORT_NONE` oddaje pakiet do `main.cpp` (`return 1`), a jeśli `next_port != LIP_PORT_NONE` od razu przekazuje ramkę dalej przez `lip_avr_send_data(next_port, ...)` (`return 0`).
- `main.cpp`: inicjalizacja Seriala, `alp_avr_init`, wysłanie komunikatu `READY` do INE, a w `loop()` ciągłe odpytywanie `alp_avr_poll()` i przekazywanie gotowych pakietów do `vq_app_handle()`.

---

### Osoba 3: Ignacy Kopka — *Węzeł `I/O` na Linuksie oraz aplikacja `2D Vector Quantization`*
**Pliki do opanowania:**
1. [arduino/src/vq_app.h](arduino/src/vq_app.h) + [arduino/src/vq_app.cpp](arduino/src/vq_app.cpp) (85 linii łącznie, 70 SLOC)
2. [linux/lip_linux.h](linux/lip_linux.h) + [linux/lip_linux.c](linux/lip_linux.c) (262 linie łącznie, 213 SLOC)
3. [linux/alp_linux.h](linux/alp_linux.h) + [linux/alp_linux.c](linux/alp_linux.c) (80 linii łącznie, 61 SLOC)
4. [linux/io_node.c](linux/io_node.c) (244 linie, 211 SLOC)

**Co musisz umieć wytłumaczyć linia po linii:**
- Jak rozdzielono warstwy na Linuksie: `lip_linux.c` (gniazdo UDP z timeoutem `SO_RCVTIMEO`, stop-and-wait `350 ms`, 16-slotowy bufor kołowy `g_rx_ring`) oraz `alp_linux.c` (`alp_io_init`, `alp_send` dokładający nagłówek ALP i wyznaczający port z `alp_route_next_port`, `alp_recv` rozpakowujący nagłówek ALP).
- Obsługa operatora w `linux/io_node.c`:
  - Opcja `1` (`demo_ping`): parsowanie adresu hex (`0xXY`), wysłanie `ALP_MSG_PING` z `seq`, odbiór `ALP_MSG_PONG`.
  - Opcja `2` (`demo_vq_load`): wczytanie $N$ wektorów w zakresie `[-16383, 16383]`, podział równy na $P = W \cdot H$ węzłów (`base = N / P`, `rem = N % P`, pierwsze `rem` węzłów dostaje `base + 1`, maks. `14` wektorów na CPU), zapakowanie wszystkich lokalnych wektorów danego CPU w **jeden** pakiet `ALP_MSG_VQ_DATA` (`3 B` nagłówka + `cnt * 4 B <= 59 B <= 60 B`) i czekanie na pusty `ALP_MSG_VQ_ACK`. Gdy $N < P$, nadmiarowe CPU dostają pakiet z `cnt = 0`.
  - Opcja `3` (`demo_vq_query`): rozesłanie `ALP_MSG_VQ_QUERY` (`qx, qy`) do wszystkich $P$ węzłów, odbiór $P$ pakietów `ALP_MSG_VQ_RESULT`, wypisanie wyników pośrednich i redukcja do globalnego minimum (z rozstrzyganiem remisów po mniejszym indeksie).
- Aplikacja na AVR w `vq_app.cpp`:
  - Obsługa `ALP_MSG_PING` $\to$ log do INE i odesłanie `ALP_MSG_PONG`.
  - Obsługa `ALP_MSG_VQ_DATA` $\to$ zapis wektorów do statycznych tablic `g_cb_x[14]`, `g_cb_y[14]` (zapisanie `g_start_idx` i `g_local_count`), odesłanie pustego `ALP_MSG_VQ_ACK`.
  - Obsługa `ALP_MSG_VQ_QUERY` $\to$ pętla po `0 .. g_local_count - 1`, obliczenie `dx`, `dy` w `int32_t`, `d2 = (uint32_t)(dx * dx + dy * dy)` (wyłącznie liczby całkowite, bez `float` i bez przepełnienia), gdy `g_local_count == 0` zwraca wartownika `(0xFFFF, 0xFFFFFFFF)`.

---

## 4. Przykładowe pytania prowadzącego na obronę i szybkie odpowiedzi

1. **„Gdzie w kodzie jest routing?”**
   Wyłącznie w `alp_route_next_port()` w [common/proto_alp.h](common/proto_alp.h), wywoływanej przez węzły końcowe i pośrednie (`alp_avr.cpp`, `alp_linux.c`). `INE` nie wywołuje tej funkcji — tylko podgląda nagłówek ALP do wyświetlenia ładnego logu `[HOP]`.
2. **„Skąd INE wie, gdzie wysłać ramkę od CPU(0,0) z portu 1?”**
   Z funkcji `resolve_link()` w [linux/ine.c](linux/ine.c). Dla portu `1` (Wschód) bierze sąsiada o współrzędnych `(sx + 1, sy)` i dostarcza ramkę na jego port przeciwny `(src_port + 2) % 4 = 3` (Zachód).
3. **„Co się stanie, jak w sieci zginie pakiet UDP albo potwierdzenie ACK?”**
   Jeśli zginie pakiet danych: nadawca nie dostanie `LIP_TYPE_ACK` w `350 ms` (Linux/INE) lub `400 ms` (AVR) i wyśle ramkę jeszcze raz z tym samym `Seq`. Jeśli zginie sam `ACK`: odbiorca dostanie retransmisję, porówna `Seq == last_rx_seq`, rozpozna duplikat, **ponownie odeśle ACK**, ale **nie przekaże duplikatu** do warstwy wyższej.
4. **„Dlaczego w zadaniu VQ nie ma `sqrt()` ani `float`, i czy `d^2` się nie przepełni?”**
   Pierwiastek jest funkcją rosnącą, więc minimum $d$ i minimum $d^2$ wskazują ten sam wektor. Współrzędne ograniczono do `[-16383, 16383]`, więc $|dx|, |dy| \le 32766$, a $dx^2 + dy^2 \le 2\,147\,221\,512 < 2^{31}-1$ — mieści się nawet w znaku `int32_t` i bez problemu w `uint32_t`.
5. **„Co się stanie, gdy liczba wektorów $N$ jest mniejsza niż liczba procesorów $P$ (np. $N=2$ na siatce `2x2`)?”**
   Węzły `0` i `1` dostaną po `1` wektorze, a węzły `2` i `3` dostaną pakiet `VQ_DATA` z `count = 0` (`g_local_count = 0`). Na zapytanie `VQ_QUERY` zwrócą wartownika `idx = 0xFFFF`, `dist^2 = 0xFFFFFFFF`, a `io_node` wypisze „brak lokalnych wektorow” i pominie je w minimum globalnym.
6. **„Dlaczego potrzebny jest osobny port `6000 + i` dla każdego Arduino?”**
   Wszystkie instancje `EBSimUnoEthCurses` działają na jednym hoście (`127.0.0.1`), więc muszą mieć unikalne porty UDP, żeby nie kolidować na gniazdach systemu Linux i żeby `INE` rozpoznawało każdy węzeł po parze `(IP, port)`.
