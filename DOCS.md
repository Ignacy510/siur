# Dokumentacja techniczna projektu PSiR — Zespół Z11

**Skład zespołu:** Ignacy Kopka, Szymon Prusaczyk, Sebastian Olek  
**Przydział:**
- **Topologia sieci połączeń:** 2D mesh (siatka prostokątna `W x H`)
- **Zadanie obliczeniowe:** 2D vector quantization (wyłącznie na liczbach całkowitych)

> Niniejszy dokument stanowi kompletną dokumentację roboczą architektury, protokołów binarnych, interfejsów warstwowych, kodu źródłowego oraz procedury uruchomienia i testowania. Jest przeznaczony do nauki przed obroną ustną oraz jako baza do przygotowania raportu końcowego.

---

## 1. Architektura ogólna systemu

System emuluje wieloprocesor z pamięcią rozproszoną (message passing) połączony statyczną siecią bezpośrednią **2D mesh** o wymiarach parametryzowanych `W x H` (`1 <= W, H <= 14`, limit `W * H <= 64` w INE):

1. **INE (`linux/ine.c`)** — proces linuksowy pełniący rolę emulatora łączy sieci połączeń (*Interconnection Network Emulator*).
   - Przeprowadza fazę *setup*: zbiera rejestracje `W * H` węzłów CPU oraz `1` węzła I/O, przydziela im adresy ALP i rozsyła konfigurację (`W`, `H`, `alp_addr`).
   - Podczas normalnej pracy **emuluje wyłącznie warstwę łącza (LIP)**: na podstawie `(węzeł źródłowy, port źródłowy)` wyznacza `(węzeł docelowy, port docelowy)` zgodnie z topologią 2D mesh i przekazuje ramkę dalej. **INE nie wykonuje routingu ALP.**
   - Zlicza metryki globalne (liczba przesłanych ramek `LIP_DATA`, średnia długość pakietu ALP, liczba ACK i retransmisji) oraz wypisuje logi przeskoków `[HOP]` i komunikaty diagnostyczne `[LOG]` z węzłów.
2. **CPU node (`arduino/src/*`)** — `W * H` niezależnych instancji emulatora Arduino UNO (`EBSimUnoEthCurses`, MCU ATmega328P, 2 KB SRAM, 32 KB Flash).
   - Każda instancja działa w osobnym katalogu roboczym z własnym portem UDP (`6000 + i`), plikami `emulino.eeprom` i `infile.txt`.
   - Implementuje stos: `ZsutEthernetUDP` -> `LIP (lip_avr)` -> `ALP + routing XY (alp_avr)` -> `aplikacja (vq_app)`.
3. **I/O node (`linux/io_node.c`)** — pojedynczy proces linuksowy do interakcji tekstowej z użytkownikiem.
   - Posiada dokładnie jedno łącze (port `0`) połączone z portem `4` węzła `CPU(0,0)`.
   - Realizuje interfejs użytkownika dla obu etapów demonstracji: testowe pakiety `ALP_PING/PONG` (Etap 1) oraz rozproszoną kwantyzację wektorową 2D VQ (Etap 2).

---

## 2. Topologia 2D mesh, numeracja portów i adresacja ALP

### 2.1. Adresacja ALP (1 bajt)
- **Węzeł CPU o współrzędnych `(x, y)`** (`0 <= x < W`, `0 <= y < H`):
  $$\text{alp\_addr} = ((x \ \& \ \text{0x0F}) \ll 4) \ | \ (y \ \& \ \text{0x0F})$$
  Przykładowo: `(0,0) -> 0x00`, `(1,0) -> 0x10`, `(0,1) -> 0x01`, `(1,1) -> 0x11`, `(2,1) -> 0x21`.
  INE przydziela adresy w kolejności wierszowej (`x = k % W`, `y = k / W` dla `k = 0 .. W*H-1`).
- **Węzeł I/O:** stały adres `0xFF` (`ALP_ADDR_IO`). Ponieważ `x, y <= 13` (`0xD`), adres `0xFF` nigdy nie koliduje z adresem żadnego CPU.

### 2.2. Numeracja portów lokalnych
Każdy węzeł CPU w siatce 2D mesh ma stopień maksymalnie 4 (porty siatki), a narożny węzeł `CPU(0,0)` ma 5. port do połączenia z I/O node:

| Numer portu | Stała (`proto_lip.h`) | Kierunek / funkcja | Łączy z sąsiadem |
|---|---|---|---|
| `0` | `LIP_PORT_N` | Północ (`y - 1`) | Port `2` (`S`) węzła `(x, y - 1)` |
| `1` | `LIP_PORT_E` | Wschód (`x + 1`) | Port `3` (`W`) węzła `(x + 1, y)` |
| `2` | `LIP_PORT_S` | Południe (`y + 1`) | Port `0` (`N`) węzła `(x, y + 1)` |
| `3` | `LIP_PORT_W` | Zachód (`x - 1`) | Port `1` (`E`) węzła `(x - 1, y)` |
| `4` | `LIP_PORT_IO` | Łącze do I/O (tylko na `CPU(0,0)`) | Port `0` węzła `I/O (0xFF)` |
| `0xF` (`15`) | `LIP_PORT_NONE` | Brak portu (ramki kontrolne / lokalne) | — |

**Reguła połączenia portów w INE (`resolve_link` w `linux/ine.c`):**
- Dla portów siatki `0..3`: `dst_port = (src_port + 2) % 4` (`0 <-> 2`, `1 <-> 3`), pod warunkiem że sąsiad mieści się w granicach `0 <= x < W`, `0 <= y < H` (niepodłączone porty brzegowe skutkują odrzuceniem ramki `[DROP]`).
- Dla łącza I/O: `IO:p0 <-> CPU(0,0):p4`.

### 2.3. Diagram grafu wieloprocesora (przykład `2x2` oraz `3x2`)

```text
Siatka 2x2:
  [IO (0xFF)]
      | p0
      |
      | p4
  [CPU(0,0) 0x00] p1 -------- p3 [CPU(1,0) 0x10]
      | p2                           | p2
      |                              |
      | p0                           | p0
  [CPU(0,1) 0x01] p1 -------- p3 [CPU(1,1) 0x11]

Siatka 3x2:
  [IO 0xFF] p0 <--> p4 [CPU(0,0) 0x00] p1 <--> p3 [CPU(1,0) 0x10] p1 <--> p3 [CPU(2,0) 0x20]
                            p2                         p2                         p2
                            |                          |                          |
                            p0                         p0                         p0
                       [CPU(0,1) 0x01] p1 <--> p3 [CPU(1,1) 0x11] p1 <--> p3 [CPU(2,1) 0x21]
```

### 2.4. Przydział portów UDP (warstwa transportowa pod LIP)

| Proces | Adres IP | Domyślny port UDP | Uwagi |
|---|---|---|---|
| `ine` | `127.0.0.1` | `5000` | Konfigurowalny argumentem CLI |
| `io_node` | `127.0.0.1` | `5099` | Konfigurowalny argumentem CLI |
| `CPU_i` (`EBSimUnoEthCurses`) | `127.0.0.1` | `6000 + i` | `i = 0 .. W*H-1`; każda instancja wymaga unikalnego portu w `node_config.h` |

---

## 3. Specyfikacja binarna protokołu LIP (`common/proto_lip.h`)

LIP (*Link Protocol*) to binarny protokół warstwy łącza przenoszony w datagramach UDP. Wszystkie pola wielobajtowe zapisywane są w **kolejności sieciowej Big-Endian** za pomocą funkcji `put_u16_be` / `get_u16_be` itd.

### 3.1. Format nagłówka LIP (4 bajty)

```text
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|Ver|  Type |Flg|  Port |  Res  |      Seq      |  PayloadLen   |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                      Payload (0..64 B)                        |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

| Pole | Rozmiar | Pozycja | Opis i dozwolone wartości |
|---|---|---|---|
| `Ver` | 2 bity | Bajt 0, bity 7..6 | Wersja protokołu: `1` (`0b01`) |
| `Type` | 4 bity | Bajt 0, bity 5..2 | `1`=`REG`, `2`=`CONFIG`, `3`=`DATA`, `4`=`LOG`, `5`=`ACK` |
| `Flg` | 2 bity | Bajt 0, bity 1..0 | Bit 0 (`0x01`): `ACK_REQ` (żądanie ACK); Bit 1 (`0x02`): `RETRANS` |
| `Port` | 4 bity | Bajt 1, bity 7..4 | Port źródłowy (węzeł -> INE) lub docelowy (INE -> węzeł): `0..4` lub `0xF` |
| `Res` | 4 bity | Bajt 1, bity 3..0 | Zarezerwowane, zawsze `0` |
| `Seq` | 8 bitów | Bajt 2 | Numer sekwencyjny ramki (`0..255` zawijany modulo 256) |
| `PayloadLen` | 8 bitów | Bajt 3 | Długość payloadu w bajtach (`0..64`, `LIP_MAX_PAYLOAD = 64`) |

Maksymalny rozmiar ramki LIP w datagramie UDP: `LIP_MAX_FRAME = 4 + 64 = 68` bajtów.

### 3.2. Typy ramek i format payloadu LIP

| Typ | Kierunek | Payload | Opis |
|---|---|---|---|
| `LIP_TYPE_REG` (`1`) | Węzeł -> INE | `[role (1 B)]` | Rejestracja węzła (`0` = CPU, `1` = I/O) |
| `LIP_TYPE_CONFIG` (`2`) | INE -> Węzeł | `[W (1 B), H (1 B), alp_addr (1 B)]` | Rozmiar siatki i przydzielony adres ALP |
| `LIP_TYPE_DATA` (`3`) | Węzeł <-> INE | `pakiet ALP (4..64 B)` | Ramka danych przenosząca pakiet warstwy ALP |
| `LIP_TYPE_LOG` (`4`) | Węzeł -> INE | `tekst ASCII (1..64 B)` | Komunikat diagnostyczny do wyświetlenia na konsoli INE |
| `LIP_TYPE_ACK` (`5`) | Odbiorca -> Nadawca | `0 B` | Potwierdzenie odbioru ramki o numerze `Seq` (`Flg = 0`) |

### 3.3. Niezawodność nad UDP (ACK, retransmisja, deduplikacja)

UDP nie gwarantuje dostarczenia datagramu, a w emulatorze `EBSimUnoEthCurses` bufor odbiorczy UDP jest jednoslotowy. Zastosowano prosty i odporny mechanizm **stop-and-wait na każdym łączu UDP między węzłem a INE**:

1. **Żądanie potwierdzenia (`ACK_REQ`):** każda ramka `REG`, `CONFIG`, `DATA`, `LOG` wysyłana jest z flagą `LIP_FLAG_ACK_REQ` oraz kolejnym numerem `Seq`.
2. **Retransmisja przy braku ACK:**
   - Nadawca czeka na `LIP_ACK` o pasującym `Seq` przez `350 ms` (`lip_linux.c`, `ine.c`) lub `400 ms` (`lip_avr.cpp`, mierzony przez `ZsutMillis()`).
   - Po upływie timeoutu ramka jest retransmitowana z ustawioną flagą `LIP_FLAG_RETRANS` (maksymalnie `12` prób w węzłach, `15` w INE).
3. **Detekcja duplikatów:** odbiorca przechowuje `last_rx_seq` (osobno dla każdego kierunku/węzła). Gdy dotrze retransmisja już odebranej ramki (`Seq == last_rx_seq`), odbiorca **ponownie odsyła `LIP_ACK`**, lecz **nie przekazuje** duplikatu do warstwy wyższej.
4. **Kolejki zapobiegające zakleszczeniom i gubieniu ramek podczas oczekiwania na ACK:**
   - **INE:** utrzymuje osobną kolejkę nadawczą (`TX_Q_CAP = 32`) w trybie stop-and-wait dla każdego węzła (maksymalnie 1 ramka w locie do danego węzła w tym samym momencie, co chroni 1-slotowy bufor `EBSimUnoEthCurses`).
   - **AVR (`lip_avr.cpp`):** podczas oczekiwania na `LIP_ACK` przychodzące ramki `LIP_DATA` są zapisywane do 2-slotowego bufora kołowego `g_rx_ring` i natychmiast potwierdzane. Jeśli oba sloty są zajęte, AVR **nie wysyła ACK**, przez co INE bezpiecznie ponawia dostarczenie po `350 ms`.
   - **Linux (`lip_linux.c`):** analogiczny bufor kołowy ma `16` slotów.

### 3.4. Diagramy sekwencji LIP

**Faza Setup:**
```text
CPU(k)                  INE                     I/O
  |-- LIP_REG(role=0) -->|                       |
  |<- LIP_ACK(seq) ------|                       |
  |                      |<-- LIP_REG(role=1) ---|
  |                      |--- LIP_ACK(seq) ----->|
  |  (wszystkie W*H CPU + 1 I/O zarejestrowane)  |
  |<- LIP_CONFIG(W,H,a) -|--- LIP_CONFIG(W,H,FF)>|
  |-- LIP_ACK(seq) ----->|<-- LIP_ACK(seq) ------|
```

**Przesyłanie ramki danych z retransmisją i ochroną przed duplikatem:**
```text
Nadawca                Odbiorca
  |-- DATA(seq=5) -------X (pakiet zgubiony)
  |  [timeout 350/400ms]
  |-- DATA(seq=5,RET) -->| (nowy seq -> dostarczono do ALP)
  |<- ACK(seq=5) --------X (ACK zgubiony)
  |  [timeout 350/400ms]
  |-- DATA(seq=5,RET) -->| (duplikat seq==5 -> zignorowany w ALP)
  |<- ACK(seq=5) --------|
```

---

## 4. Specyfikacja binarna protokołu ALP (`common/proto_alp.h`)

ALP (*Application Layer Protocol*) działa wewnątrz payloadu `LIP_TYPE_DATA` i odpowiada za adresację końcową, routing wieloskokowy po siatce 2D mesh oraz przenoszenie danych aplikacji.

### 4.1. Format nagłówka ALP (4 bajty)

```text
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|    SrcAddr    |    DstAddr    |MsgType|  TTL  |  PayloadLen   |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                     ALP Payload (0..60 B)                     |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

| Pole | Rozmiar | Pozycja | Opis |
|---|---|---|---|
| `SrcAddr` | 8 bitów | Bajt 0 | Adres ALP nadawcy (`0xXY` lub `0xFF`) |
| `DstAddr` | 8 bitów | Bajt 1 | Adres ALP odbiorcy (`0xXY` lub `0xFF`) |
| `MsgType` | 4 bity | Bajt 2, bity 7..4 | Typ komunikatu aplikacyjnego (`1..7`) |
| `TTL` | 4 bity | Bajt 2, bity 3..0 | Czas życia w przeskokach (start `15`, `-1` na każdym węźle tranzytowym) |
| `PayloadLen` | 8 bitów | Bajt 3 | Długość payloadu ALP w bajtach (`0..60`, `ALP_MAX_PAYLOAD = 60`) |

### 4.2. Format payloadów pakietów ALP (Big-Endian)

| `MsgType` | Nazwa | Kierunek | Układ bajtów payloadu |
|---|---|---|---|
| `1` | `ALP_MSG_PING` | I/O -> CPU | `[seq (u16, 2B)] [text (0..32 B ASCII)]` |
| `2` | `ALP_MSG_PONG` | CPU -> I/O | `[seq (u16, 2B)] [text (0..32 B ASCII)]` |
| `3` | `ALP_MSG_VQ_INIT` | I/O -> CPU | `[total_N (u16)] [start_idx (u16)] [local_count (u16)]` (`6 B`) |
| `4` | `ALP_MSG_VQ_CODEBOOK` | I/O -> CPU | `[local_offset (u16)] [count (u8)] [reserved (u8)] [x0 (i16), y0 (i16), ...]` (max `12` wektorów = `52 B`) |
| `5` | `ALP_MSG_VQ_QUERY` | I/O -> CPU | `[query_id (u16)] [qx (i16)] [qy (i16)]` (`6 B`) |
| `6` | `ALP_MSG_VQ_RESULT` | CPU -> I/O | `[query_id (u16)] [best_idx (u16)] [best_dist_sq (u32)]` (`8 B`) |
| `7` | `ALP_MSG_VQ_ACK` | CPU -> I/O | `[ack_type (u8: 1=INIT, 2=CODEBOOK)] [status (u8: 0=OK)]` (`2 B`) |

### 4.3. Algorytm routingu XY (`alp_route_next_port`)

Zastosowano klasyczny **routing wymiarowy XY** (najpierw redukcja różnicy po osi X, następnie po osi Y), który w siatce 2D mesh jest deterministyczny, minimalny (najkrótsza ścieżka Manhattan) i wolny od zakleszczeń (*deadlock-free*).

```text
funkcja alp_route_next_port(my_addr, dst_addr):
  jesli my_addr == dst_addr: zwroc LIP_PORT_NONE (dostarcz lokalnie)
  jesli my_addr == 0xFF (IO): zwroc 0 (jedyne lacze IO -> CPU(0,0))

  (mx, my) = wspolrzedne z my_addr
  jesli dst_addr == 0xFF (IO):
    jesli mx == 0 i my == 0: zwroc LIP_PORT_IO (port 4)
    jesli mx > 0:           zwroc LIP_PORT_W  (port 3)
    w p.p. (my > 0):        zwroc LIP_PORT_N  (port 0)

  (dx, dy) = wspolrzedne z dst_addr
  jesli dx > mx: zwroc LIP_PORT_E (port 1)
  jesli dx < mx: zwroc LIP_PORT_W (port 3)
  jesli dy > my: zwroc LIP_PORT_S (port 2)
  jesli dy < my: zwroc LIP_PORT_N (port 0)
  zwroc LIP_PORT_NONE
```

**Przykład trasy zaobserwowanej w testach (siatka `2x2`):**
- Wysłanie `ALP_PING` z `I/O (0xFF)` do `CPU(1,1) (0x11)`:
  1. `IO(0xFF):p0` -> `CPU(0,0):p4` (`ttl=15`)
  2. `CPU(0,0)` widzi `dx=1 > mx=0` -> przekazuje przez `p1 (E)` do `CPU(1,0):p3` (`ttl=14`)
  3. `CPU(1,0)` widzi `dx==mx=1`, `dy=1 > my=0` -> przekazuje przez `p2 (S)` do `CPU(1,1):p0` (`ttl=13`)
  4. `CPU(1,1)` widzi `my_addr == dst_addr` -> dostarcza do aplikacji (`vq_app_handle`).
- Powrót `ALP_PONG` z `CPU(1,1) (0x11)` do `I/O (0xFF)`:
  1. `CPU(1,1)` widzi `mx=1 > 0` -> przekazuje przez `p3 (W)` do `CPU(0,1):p1` (`ttl=15`)
  2. `CPU(0,1)` widzi `mx=0, my=1 > 0` -> przekazuje przez `p0 (N)` do `CPU(0,0):p2` (`ttl=14`)
  3. `CPU(0,0)` widzi `mx=0, my=0` i `dst == 0xFF` -> przekazuje przez `p4 (IO)` do `IO(0xFF):p0` (`ttl=13`).

---

## 5. Interfejsy między warstwami

### 5.1. Strona CPU node (Arduino UNO)

- **Interfejs `ALP <-> LIP` (`arduino/src/lip_avr.h`):**
  - `int lip_avr_init(uint16_t local_port, const uint8_t ine_ip[4], uint16_t ine_port)` — inicjalizuje `ZsutEthernetUDP`.
  - `int lip_avr_register(uint8_t role, uint8_t *out_w, uint8_t *out_h, uint8_t *out_alp_addr)` — wysyła `LIP_REG` i czeka na `LIP_CONFIG`.
  - `int lip_avr_send_data(uint8_t port, const uint8_t *alp_pkt, uint8_t len)` — wysyła pakiet ALP w ramce `LIP_DATA` z ACK i retransmisją.
  - `uint8_t lip_avr_recv_data(uint8_t *out_port, uint8_t *out_buf, uint8_t max_len)` — nieblokująco odbiera ramkę `LIP_DATA`.
  - `int lip_avr_send_log(const char *msg)` — wysyła log tekstowy `LIP_LOG` do INE.
  - `void lip_avr_maintain(void)` — utrzymanie stosu `ZsutEthernet`.
- **Interfejs `App <-> ALP` (`arduino/src/alp_avr.h`):**
  - `int alp_avr_init(uint16_t local_port, const uint8_t ine_ip[4], uint16_t ine_port)` — uruchamia LIP i rejestruje węzeł CPU.
  - `int alp_avr_send(uint8_t dst_addr, uint8_t msg_type, const uint8_t *payload, uint8_t len)` — pakuje nagłówek ALP, wyznacza port z `alp_route_next_port` i przekazuje do LIP.
  - `int alp_avr_poll(alp_hdr_t *out_hdr, uint8_t *out_payload, uint8_t max_len)` — odbiera ramkę z LIP; pakiety tranzytowe przekazuje dalej (z dekrementacją `TTL` i logiem `FWD`), a pakiety lokalne zwraca do aplikacji (`return 1`).
  - `void alp_avr_log(const char *msg)` — przekazuje log diagnostyczny do LIP.

### 5.2. Strona I/O node (Linux)

- **Interfejs `ALP <-> LIP` (`linux/lip_linux.h`):** `lip_init`, `lip_close`, `lip_register`, `lip_send_data`, `lip_send_log`, `lip_recv_data(out_port, out_buf, max_len, timeout_ms)`.
- **Interfejs `App <-> ALP` (`linux/alp_linux.h`):** `alp_io_init`, `alp_io_close`, `alp_send`, `alp_recv(out_hdr, out_payload, max_len, timeout_ms)`, `alp_log`.

---

## 6. Zadanie obliczeniowe: 2D Vector Quantization

### 6.1. Podział problemu i arytmetyka całkowitoliczbowa

Dla książki kodowej o rozmiarze $N$ wektorów $(x_0, y_0), \dots, (x_{N-1}, y_{N-1})$ oraz punktu zapytania $(q_x, q_y)$ wyznaczamy indeks $i \in \{0, \dots, N-1\}$ minimalizujący kwadrat odległości euklidesowej:
$$d_i^2 = (x_i - q_x)^2 + (y_i - q_y)^2$$
- **Brak liczb zmiennoprzecinkowych (`float`/`double`):** pierwiastek $\sqrt{\cdot}$ jest funkcją monotonicznie rosnącą dla wartości nieujemnych, więc minimalizacja $d_i^2$ daje identyczny wynik jak minimalizacja odległości euklidesowej.
- **Brak przepełnienia całkowitego:** współrzędne ograniczono do `[-16383, 16383]`, skąd $|x_i - q_x| \le 32766$, więc $d_i^2 \le 2 \cdot 32766^2 = 2\,147\,221\,512 < 2^{31}-1 < 2^{32}-1$. Zarówno `int32_t` przy mnożeniu, jak i `uint32_t` przy sumie mieszczą wynik bez przepełnienia na AVR i na Linuksie.
- **Deterministyczne rozstrzyganie remisów:** przy równej wartości $d^2$ wygrywa mniejszy globalny indeks wektora.
- **Partycjonowanie na $P = W \cdot H$ węzłów CPU:** węzeł o numerze $k = y \cdot W + x$ otrzymuje `local_count = (N / P) + (k < N % P ? 1 : 0)` wektorów od indeksu `start_idx`. Gdy $N < P$, nadmiarowe węzły dostają `local_count = 0` i na zapytanie zwracają wartownika `(0xFFFF, 0xFFFFFFFF)`.

### 6.2. Przepływ obliczeń i budżet pamięci AVR

1. **Dystrybucja:** `io_node` wysyła do każdego CPU `ALP_VQ_INIT` (czeka na `VQ_ACK`), a następnie porcje po maks. `12` wektorów w pakietach `ALP_VQ_CODEBOOK` (każdy potwierdzany przez `VQ_ACK`).
2. **Zapytanie i redukcja:** `io_node` rozsyła `ALP_VQ_QUERY(query_id, qx, qy)` do wszystkich `P` węzłów CPU. Każdy CPU wylicza lokalne minimum i odsyła `ALP_VQ_RESULT(query_id, best_idx, best_dist_sq)`. `io_node` wypisuje wszystkie wyniki cząstkowe i wyznacza globalne minimum.
3. **Zużycie pamięci na Arduino UNO (zmierzone przez `platformio run`):**
   - Limit wektorów na węzeł: `ALP_VQ_MAX_LOCAL_VECTORS = 32` (`32 * 4 B = 128 B` SRAM).
   - Całkowite zużycie statyczne SRAM: **808 B / 2048 B (39.5%)**.
   - Całkowite zużycie Flash: **7680 B / 32256 B (23.8%)**.

---

## 7. Środowisko, kompilacja i instrukcja uruchomienia demo

### 7.1. Maszyna wirtualna VirtualBox (`iot`)
- **Nazwa VM w VirtualBox:** `"iot"` (Debian 64-bit, 4 GB RAM, 4 vCPU)
- **Dostęp SSH:** `ssh -p 2222 student@127.0.0.1` (hasło `student77`, `root` również `student77`)
- **Narzędzia w VM:** `gcc`, `make`, `EBSimUnoEthCurses` (`/usr/local/bin/EBSimUnoEthCurses`), `platformio` (`/usr/local/bin/platformio -> /home/student/.platformio/penv/bin/platformio`).

### 7.2. Ważne szczegóły techniczne emulatora `EBSimUnoEthCurses`
1. Emulator **wymaga obecności obu plików** `emulino.eeprom` oraz `infile.txt` w katalogu bieżącym, z którego jest uruchamiany (w przeciwnym razie natychmiast kończy pracę z błędem `infile.txt is not accessable!`).
2. Jako aplikacja `ncurses`, emulator uruchomiony w tle wymaga własnego pseudoterminala (**PTY**) z odczytem wyjścia — zapewnia to wbudowany wrapper `python3` (`pty.fork()`) w `scripts/run_demo.sh`.
3. Metoda `ZsutEthernetUDP::write()` oraz `endPacket()` w bibliotece `ZsutEthernetUdp.cpp` zawsze zwracają `0` (udokumentowane ograniczenie emulatora), więc kod AVR nie traktuje `0` jako błędu. Nadmiarowe bajty z odebranego datagramu są doczytywane pętlą `while (Udp.parsePacket() > 0) Udp.read();` zamiast `Udp.flush()`.

### 7.3. Kompilacja i uruchomienie krok po kroku na VM

```bash
cd ~/psir_z11

# 1. Kompilacja ine, io_node oraz obrazow .hex dla siatki 2x2 (domyslnie) lub np. 3x2:
./scripts/build_all.sh 2 2

# 2. Uruchomienie calego srodowiska (INE w tle + 4x EBSimUnoEthCurses + io_node na pierwszym planie):
./scripts/run_demo.sh 2 2
```

Aby podczas demonstracji podglądać logi przejść hop-by-hop i komunikaty węzłów w drugim oknie terminala SSH:
```bash
tail -f ~/psir_z11/run/ine.log
```

Zatrzymanie awaryjne wszystkich procesów demo:
```bash
./scripts/stop_demo.sh
```

### 7.4. Przebieg demonstracji odbiorowej (slajdy 72–73)
1. **Setup:** po uruchomieniu `./scripts/run_demo.sh 2 2` w `ine.log` widać rejestrację 4 węzłów CPU (`0x00, 0x10, 0x01, 0x11`) oraz `IO(0xFF)`, rozesłanie `LIP_CONFIG` i komunikaty `READY`.
2. **Etap 1 — pakiet testowy ALP i routing hop-by-hop:**
   - W menu `io_node` wybrać opcję `1`, podać kolejno różne adresy (np. `0 0`, `1 0`, `0 1`, `0x11`).
   - W `io_node` obserwujemy odbiór `ALP_PONG` i RTT, a w `ine.log` każdy przeskok `[HOP]` oraz logi `[LOG]` z węzłów pośrednich (`FWD`) i docelowego (`RX PING ... -> TX PONG`).
3. **Etap 2 — rozproszone 2D Vector Quantization:**
   - Wybrać opcję `3` (przykładowa książka `N=10`) i podać np. `3 3` (test remisu między `[8]=(3,4)` i `[9]=(4,3)` -> wygrywa indeks `8`, `dist^2=1`), potem opcję `4` z punktami `18 6` (`indeks 3`, `dist^2=5`) oraz `-55 -48` (`indeks 7`, `dist^2=29`), albo opcję `2` do ręcznego podania książki kodowej.
   - `io_node` prezentuje wyniki cząstkowe z każdego CPU oraz wynik globalny.

---

## 8. Przewodnik po kodzie źródłowym (do obrony ustnej)

- [common/proto_lip.h](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/common/proto_lip.h) — definicje stałych LIP, bitowe pakowanie/rozpakowywanie 4-bajtowego nagłówka oraz funkcje konwersji Big-Endian (`put_u16_be`, `get_u16_be`, `put_i16_be`, `get_i16_be`, `put_u32_be`, `get_u32_be`) gwarantujące zgodność między AVR (8-bit little-endian) i x86_64 (64-bit little-endian).
- [common/proto_alp.h](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/common/proto_alp.h) — makra adresacji `ALP_MAKE_ADDR(x, y)`, stałe pakietów ALP, pakowanie nagłówka ALP oraz funkcja `alp_route_next_port()` realizująca bezstanowy routing XY po siatce 2D mesh.
- [linux/ine.c](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/linux/ine.c) — pętla `select()` obsługująca jedno gniazdo UDP. Funkcja `handle_reg()` rejestruje węzły, `resolve_link()` mapuje `(src_node, src_port) -> (dst_node, dst_port)` bez zaglądania w routing ALP, a `tx_enqueue`/`tx_pump`/`check_retransmissions` utrzymują osobne kolejki stop-and-wait dla każdego węzła.
- [linux/lip_linux.c](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/linux/lip_linux.c) i [linux/alp_linux.c](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/linux/alp_linux.c) — rozdzielone warstwy LIP i ALP po stronie Linuksa; `lip_linux.c` obsługuje ACK/retransmisję i 16-slotowy bufor kołowy, a `alp_linux.c` udostępnia proste `alp_send` / `alp_recv`.
- [linux/io_node.c](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/linux/io_node.c) — tekstowe menu operatora, podział książki kodowej (`distribute_codebook`), rozsyłanie zapytań (`run_vq_query`) i redukcja wyników częściowych.
- [arduino/src/lip_avr.cpp](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/arduino/src/lip_avr.cpp) — warstwa LIP nad `ZsutEthernetUDP`: używa `ZsutMillis()` zamiast `millis()`, buforuje do 2 ramek przychodzących w trakcie oczekiwania na ACK i wstrzymuje ACK przy pełnym buforze.
- [arduino/src/alp_avr.cpp](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/arduino/src/alp_avr.cpp) — funkcja `alp_avr_poll()` odróżnia pakiety lokalne od tranzytowych; tranzytowe przekazuje dalej zgodnie z `alp_route_next_port()` po dekrementacji `TTL`.
- [arduino/src/vq_app.cpp](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/arduino/src/vq_app.cpp) — logika aplikacji `PING -> PONG` oraz przechowywanie lokalnego fragmentu książki kodowej (`g_cb_x`, `g_cb_y`) i całkowitoliczbowe wyznaczanie lokalnego minimum `d^2`.
- [arduino/src/main.cpp](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/arduino/src/main.cpp) i [arduino/src/node_config.h](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/arduino/src/node_config.h) — jedyne miejsce użycia `CPU_UDP_PORT` (dzięki czemu `build_all.sh` przy budowaniu kolejnych instancji `.hex` rekompiluje tylko `main.cpp` w ~0.86 s na węzeł).
- [scripts/build_all.sh](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/scripts/build_all.sh), [scripts/run_demo.sh](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/scripts/run_demo.sh), [scripts/stop_demo.sh](file:///c:/Users/ignac/Documents/Studia/SEM5/PSIR/Projekt/scripts/stop_demo.sh) — automatyzacja kompilacji i uruchamiania wieloprocesorowego środowiska.
