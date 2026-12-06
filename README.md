# ◈ AETHER-CORE

**Silicon-Chaos Harvester × Chronos-VM – ein Labor für Hardware-Zufall und zeitumkehrbares Rechnen**

Live unter **https://phillipf.isroot.in**

AETHER-CORE ist ein einzelnes, natives C++20-Programm. Es holt physikalischen Zufall aus dem Timing-Verhalten
eines echten Prozessors und betreibt eine eigene virtuelle CPU, deren Befehle sich alle exakt rückgängig machen
lassen. Beides ist verbunden: Die virtuelle CPU kann einen Schlüssel aus dem Silizium laden, damit Daten
verschlüsseln und den ganzen Vorgang danach Takt für Takt rückwärts abspielen, bis der Klartext wieder dasteht.
Das geht ohne Verlaufsprotokoll und ohne gespeicherte Zwischenstände.

Alles lässt sich im Browser beobachten und bedienen: Oszilloskop, Register, Speicher-Heatmap und ein
Zeitregler, mit dem man die CPU vor- und zurückspult.

---

## Inhalt

1. [Warum es dieses Projekt gibt](#1-warum-es-dieses-projekt-gibt)
2. [Die Ideen dahinter, kurz erklärt](#2-die-ideen-dahinter-kurz-erklärt)
3. [Was man auf der Website tun kann](#3-was-man-auf-der-website-tun-kann)
4. [Architektur](#4-architektur)
5. [Subsystem A – Silicon-Chaos Harvester](#5-subsystem-a--silicon-chaos-harvester)
6. [Subsystem B – Chronos-VM](#6-subsystem-b--chronos-vm)
7. [Fusion – Silicon-Seeded Reversible Execution](#7-fusion--silicon-seeded-reversible-execution)
8. [Befehlssatz-Referenz](#8-befehlssatz-referenz)
9. [Web-Server und WebSocket-Protokoll](#9-web-server-und-websocket-protokoll)
10. [Installation und Betrieb](#10-installation-und-betrieb)
11. [Tests und Messergebnisse](#11-tests-und-messergebnisse)
12. [Designentscheidungen – warum so und nicht anders](#12-designentscheidungen--warum-so-und-nicht-anders)
13. [Ehrliche Grenzen](#13-ehrliche-grenzen)
14. [Sicherheit](#14-sicherheit)
15. [Fehlersuche](#15-fehlersuche)
16. [Projektstruktur](#16-projektstruktur)
17. [Weiterführende Begriffe](#17-weiterführende-begriffe)

---

## 1. Warum es dieses Projekt gibt

Computer gelten als vollkommen deterministisch und als Einbahnstraße. AETHER-CORE stellt beide Annahmen
auf die Probe und macht das Ergebnis sichtbar.

**These 1: Ein deterministischer Prozessor enthält trotzdem echten Zufall.**
Zwei Kerne, die um dieselbe Cache-Line kämpfen, laufen nie exakt gleich. Kohärenzprotokoll, Taktdomänen,
Interrupts, thermisches Rauschen und der Hypervisor sorgen dafür, dass jede Messung um ein paar Nanosekunden
schwankt. Dieser Jitter ist nicht vorhersagbar. Das Projekt zeigt, wie man ihn misst, wie viel brauchbare
Entropie wirklich darin steckt und wie man daraus saubere Zufallsbytes macht. Dazu gehört auch die ehrliche
Seite: Nach dem Hashen sieht *jeder* Bitstrom perfekt zufällig aus. Deshalb zeigt die Oberfläche die
Rohqualität vor der Aufbereitung.

**These 2: Rechnen muss keine Information vernichten.**
Fast jeder normale Befehl löscht Information. `x = 0` lässt sich nicht rückgängig machen, weil der alte
Wert weg ist. Rolf Landauer zeigte 1961, dass genau dieses Löschen physikalisch Energie kostet. Charles
Bennett zeigte 1973, dass man jede Berechnung auch *umkehrbar* formulieren kann. Die Chronos-VM setzt das
praktisch um. Jeder Befehl ist eine Bijektion, also eine umkehrbare Abbildung. Deshalb braucht die
Maschine kein Undo-Log, um rückwärts zu laufen: Der aktuelle Zustand enthält schon alles, um den
vorherigen exakt zu berechnen.

**These 3: Beides passt zusammen.**
Zufall bringt neue Information ins System, Umkehrbarkeit verbietet ihren Verlust. Die Fusion zeigt, wo die
Grenze liegt. Zufall darf *einmal* am Anfang hinein, als Startwert in `R_SILICON`. Danach muss jede
Veränderung umkehrbar sein. So entsteht eine Verschlüsselung, deren Entschlüsselung einfach „die Zeit
zurückdrehen“ ist.

**Wozu das gut ist:**

- **Lernen und Zeigen:** Hardware-Entropie, Debiasing, kryptografische Konditionierung, Fingerprinting,
  AES-GCM, reversible Befehlssätze, Feistel-Netze und Bennetts Trick, alles live und anfassbar.
- **Low-Level-Handwerk:** Thread-Pinning, Cache-Line-Ausrichtung, lockfreie Atomics, Zeitstempelzähler,
  CPUID, ein selbst geschriebener HTTP- und WebSocket-Server nach RFC 6455, ein eigener Assembler.
- **Experimentierplattform:** Eigene reversible Programme schreiben, assemblieren und vor- und rückwärts
  ausführen. Der Assembler lehnt alles ab, was nicht umkehrbar wäre, und erklärt warum.

AETHER-CORE ist ein **Labor und eine Demonstration**, kein Ersatz für das Kryptosystem des
Betriebssystems. Details stehen in [Abschnitt 13](#13-ehrliche-grenzen).

---

## 2. Die Ideen dahinter, kurz erklärt

| Begriff | Bedeutung hier |
|---|---|
| **Jitter** | Schwankung der Dauer einer eigentlich identischen Operation, gemessen in Takten des Zeitstempelzählers. |
| **Race Condition** | Zwei Kerne schreiben gleichzeitig in dieselbe Speicherstelle. Wer „gewinnt“, entscheidet die Hardware. |
| **Von-Neumann-Debiasing** | Bitpaare `01`→0, `10`→1, `00`/`11` verwerfen. Entfernt Schieflage (mehr Einsen als Nullen), wenn die Bits unabhängig sind. |
| **Konditionierung** | Viele leicht unvollkommene Bits werden per Hash (SHA3-512) zu weniger, gleichmäßig verteilten Bits verdichtet. |
| **Shannon-Entropie pro Bit** | 1,0 = jedes Bit ist eine faire Münze, 0 = vollständig vorhersagbar. |
| **PUF** | *Physically Unclonable Function*: ein Fingerabdruck aus Fertigungsstreuungen eines einzelnen Chips. |
| **Bijektion** | Eine Abbildung, bei der jedes Ergebnis genau einen Ursprung hat, also umkehrbar. |
| **Feistel-Netz** | Chiffrenbauweise, bei der die Rundenfunktion selbst nicht umkehrbar sein muss. Die Gesamtstruktur ist es trotzdem. |
| **Zero-History** | Es wird nichts mitgeschrieben. Der Weg zurück wird ausschließlich aus dem aktuellen Zustand berechnet. |

---

## 3. Was man auf der Website tun kann

Die Kopfleiste zeigt Verbindungsstatus (`LINK`), das Ergebnis des Selbsttests und die aktuelle
Entropierate. Drei Tabs:

### Tab 01 – Silicon-Chaos Lab
- **RDTSC-Jitter-Oszilloskop:** Live-Wellenform der gemessenen Dauer jeder Race-Iteration, in Ticks des
  Zeitstempelzählers. Dazu Median, Bereich P2–P98, Umrechnung in Nanosekunden und Samples pro Sekunde.
- **Core-Race:** Wie oft Kern A bzw. Kern B die umkämpfte Cache-Line im Moment des Zurücklesens „besaß“,
  als Balken und als Verlauf.
- **Entropie-Analyse:** Shannon-Entropie pro Bit für Rohstrom, nach Von-Neumann und für die Ausgabe. Dazu
  Ausgaberate, Bitzähler und Pool-Füllstand.
- **True-RNG:** 16 B bis 1 KB echte, konditionierte Zufallsbytes als Hex.
- **Silicon-ID / Fingerprint:** Prozessor, CPUID-Signatur, Silicon-ID (SHA3-512), Timing-Signatur mit
  Stabilitätsangabe, gemessene Latenzen, CPUID-Details.
- **Silicon-Vault:** Text mit AES-256-GCM ver- und entschlüsseln. Den Block kann nur diese
  CPU-Installation wieder öffnen.

### Tab 02 – Chronos-VM Lab
- **Assembler-Editor** mit Zeilennummern, rot markierter Fehlerzeile und gelb markierter aktueller Zeile
  (PC). Drei Beispiele: *Fibonacci-Pendel*, *Feistel-Chiffre (16 Runden)*, *Silicon-Chaos-Mixer*.
- **Takt-Steuerung:** `−10.000`, `−1`, `+1`, `+10.000`, kontinuierliches Vor- und Rückwärtslaufen
  (30 bis 300.000 Takte/s) und der **Time-Scrubber**, mit dem man beliebig in der Zeit springt.
- **Register:** R0–R15 und R_SILICON in Hex. Was sich im letzten Schritt geändert hat, leuchtet auf.
- **Speicher:** Heatmap der 64 KB (1 Zelle = 64 Byte, Helligkeit = gesetzte Bits) und Hexdump der ersten
  256 Byte.
- Die Anzeige **„Verlaufsspeicher: 0 Byte“** ist wörtlich gemeint.

### Tab 03 – Fusion-Mode
1. Text eingeben (max. 256 Byte UTF-8).
2. **„Silizium-Schlüssel laden & verschlüsseln“:** Der Harvester liefert 64 Bit in `R_SILICON`, ein
   generiertes Programm leitet daraus den Schlüssel ab und verschlüsselt in ≈ 50.000 Takten. Das läuft
   automatisch in etwa 3 Sekunden ab.
3. Jede Speicherzelle wird als Kachel angezeigt: **grün** = gleich wie im Klartext, **orange** = verändert.
4. **„Zurückspulen“** oder der Scrubber rechnet alles zurück, bis 100,0 % Übereinstimmung erreicht sind.

Das Fusion-Programm ist ein normales Chronos-Programm. Es erscheint auch im Editor von Tab 02 und kann dort
Takt für Takt untersucht werden.

---

## 4. Architektur

```
                         Browser (Vanilla JS + Canvas)
                                     │  HTTPS / WSS
                                     ▼
                ┌──────────── Caddy (TLS, Let's Encrypt) ───────────┐
                │        phillipf.isroot.in → 127.0.0.1:5100        │
                └───────────────────────────────────────────────────┘
                                     │  HTTP + WebSocket (/ws)
┌────────────────────────────────── aether-core (C++20) ──────────────────────────────────┐
│                                                                                          │
│  server.cpp ── HTTP (statische Dateien, /healthz) ── WebSocket RFC 6455 ── Sitzungen     │
│      │                         │                                                         │
│      │        Telemetrie-Thread (30 FPS) ◄── Snapshot ──┐                                │
│      ▼                                                   │                               │
│  pro Verbindung: eigene Chronos-VM                       │                               │
│      │  R_SILICON-Seed                                   │                               │
│      ▼                                                   │                               │
│  chronos.cpp: Assembler · VM · Selbsttest · Fusion       │                               │
│                                                          │                               │
│  chaos.cpp:  Racer A (CPU x) ⇄ Cache-Line ⇄ Racer B (CPU y)                              │
│              → Rohbits → Von-Neumann → SHA3-512 → 64-KB-Pool → TRNG / Seeds / Nonces     │
│              Fingerprint (CPUID + Timing) · Vault (AES-256-GCM)                          │
│                                                                                          │
│  crypto.cpp: OpenSSL (SHA3, SHA-256, SHA-1, Base64, AES-GCM)                             │
└──────────────────────────────────────────────────────────────────────────────────────────┘
```

**Startreihenfolge** (`main.cpp`):
1. Harvester anlegen: Zeitstempelzähler kalibrieren, zwei Kerne auswählen.
2. Fingerprint messen, *bevor* die Racer starten, damit sie das Timing-Profil nicht verfälschen.
3. Racer-Threads starten.
4. **Chronos-Selbsttest.** Schlägt er fehl, beendet sich das Programm mit Code 2. Ein Server mit kaputter
   Umkehrbarkeit geht nie online.
5. Vault laden bzw. Seed erzeugen.
6. HTTP/WebSocket-Server starten.

---

## 5. Subsystem A – Silicon-Chaos Harvester

### 5.1 Kernwahl und Pinning
- `sched_getaffinity` ermittelt die erlaubten CPUs. Aus `/sys/devices/system/cpu/cpuN/topology/` werden
  bevorzugt zwei CPUs auf **verschiedenen physischen Kernen** gewählt, also keine Hyperthread-Geschwister.
- Jeder Racer pinnt sich mit `pthread_setaffinity_np` fest auf seine CPU.
- **Fallback:** Wird das Pinning verweigert (z. B. durch eingeschränkte Container-Rechte), laufen die Threads
  ungepinnt weiter. Die Oberfläche zeigt den Grund an. Bei nur einer CPU laufen die Rennen zeitgeteilt.

### 5.2 Das Rennen
```cpp
struct alignas(64) RaceLine { std::atomic<uint64_t> v; };   // exakt eine Cache-Line (static_assert)
```
Jede Iteration jedes Racers:
1. `t0 = rdtsc()`
2. eigene Kennung (Bit 63 = Kern-ID) und Zähler mit `memory_order_relaxed` in die Line schreiben
3. die Line viermal lesen, um die Kohärenz-Kollision zu provozieren, dann den Besitzer zurücklesen
4. `t1 = rdtsc()`, `Δ = t1 − t0`

Rohbit = `Parität( (Δ ⊕ Δ_vorher) & 0xFF ) ⊕ [Besitzer ≠ ich]`

Der Rohbit verknüpft also zwei unabhängige Quellen: das Timing-Rauschen und den Ausgang des Rennens.

**Zeitstempelzähler:** x86 `__rdtsc()`, ARM64 `mrs cntvct_el0` (mit `isb`), sonst `steady_clock`.

### 5.3 Aufbereitung
```
Rohbits ──► Von-Neumann ──► 256 Byte ──► SHA3-512(0x01 ‖ chain ‖ Zähler ‖ 256 B) ──► 64 Byte Ausgabe
                                    └──► SHA3-512(0x02 ‖ chain ‖ Zähler ‖ 256 B) ──► neue chain
```
- **4:1-Verdichtung:** 256 entzerrte Bytes ergeben 64 Ausgabebytes. Selbst bei nur 2 bit Entropie pro
  Eingabebyte ist die Ausgabe voll entropisch.
- Ausgabe und Verkettungswert werden mit getrennten Domänen-Bytes erzeugt. Die Ausgabe verrät also nicht den
  internen Zustand.
- Jedes Ausgabebyte wird **genau einmal** herausgegeben und danach aus dem Pool entfernt.
- Pool: max. 64 KB.

### 5.4 Schonbetrieb
- Bursts von 4.096 Iterationen (≈ 0,5 ms), danach 2 ms Pause. Das ergibt etwa 20 % Auslastung auf zwei
  Kernen, solange der Harvester aktiv ist.
- **Aktiv**, wenn jemand Tab 01 offen hat, jemand Zufall anfordert oder der Pool unter 50 % liegt. Sonst
  schlafen die Racer. Gemessen braucht der Daemon im Mittel ~13 % eines Kerns und ~1,6 MB RAM.

### 5.5 Messgrößen
- **Shannon pro Bit** (Roh / Von-Neumann): Anteil Einsen p, gleitend gemittelt, H = −p·log₂p − (1−p)·log₂(1−p).
- **Ausgabe:** Byte-Histogramm, H/8.
- **Jitter-Samples:** jede 16. Iteration, pro Telemetrie-Frame höchstens 600.

### 5.6 Silicon-ID und Timing-Signatur
**Silicon-ID** = SHA3-512 über stabile CPUID-Deskriptoren:
Hersteller, Brand-String, Family/Model/Stepping, Feature-Flags (Leaf 1 und 7), Cache-Geometrie (Leaf 4),
L2-Info (0x80000006). Das OS-abhängige OSXSAVE-Bit und die APIC-ID pro Kern sind bewusst ausgeklammert,
damit der Wert über Neustarts stabil bleibt. Auf ARM werden die MIDR-Felder aus `/proc/cpuinfo` verwendet.

**Timing-Signatur** = SHA3-512 über ein quantisiertes Latenzprofil. Gemessen werden 3 Läufe auf einem
gepinnten Kern:

| Merkmal | Methode |
|---|---|
| rdtsc→rdtsc | Median von 20.001 direkt aufeinanderfolgenden Zählerlesungen |
| L1-Ladelatenz | Pointer-Chase durch eine zufällige zyklische Permutation (Sattolo) in 16 KB |
| Speicher-Ladelatenz | dasselbe in 128 MB, größer als der L3 |
| Kern↔Kern Ping-Pong | 20.000 Rundreisen eines Flags zwischen den beiden Racer-Kernen |

Quantisierung: `round(log₂(Median) · 4)`, also Viertel-Oktaven. Die **Stabilität** gibt an, welcher Anteil
der Merkmale in allen drei Läufen gleich quantisiert wurde.

### 5.7 Silicon-Vault
```
Schlüssel  = SHA3-256("AETHER-CORE/vault/v1" ‖ Silicon-ID ‖ Installations-Seed)
Block      = Base64( 'A' 'C' 0x01 ‖ IV(12, aus dem Harvester) ‖ Chiffrat ‖ GCM-Tag(16) )
AAD        = "AETHER-CORE/vault/v1"
```
- Der Schlüssel wird **bei jeder Operation neu abgeleitet, nie gespeichert** und danach aus dem Speicher
  gelöscht.
- Der Installations-Seed (32 Byte) wird beim ersten Start aus dem Harvester gezogen und mit `O_EXCL`, Modus
  `0600` in `data/vault.seed` abgelegt.
- Ein falscher Prozessor, ein fehlender Seed oder eine einzige veränderte Base64-Stelle führt dazu, dass
  GCM die Entschlüsselung ablehnt.
- Max. 16 KB Klartext.
- Angezeigt wird nur eine **Key-ID** (Hash des Schlüssels), niemals der Schlüssel selbst.

---

## 6. Subsystem B – Chronos-VM

### 6.1 Maschinenmodell
| Element | Beschreibung |
|---|---|
| `R0`–`R15` | 16 × 64-Bit-Allzweckregister, starten bei 0 |
| `R_SILICON` (`RS`) | 64-Bit-Hardware-Register, beim Laden mit Entropie aus dem Harvester belegt, als Quelle lesbar, nur per `ENTROPY_INJECT` veränderlich |
| Speicher | 64 KB linear, 64-Bit-Zugriffe little-endian an Adresse `R & 0xFFF8` |
| `PC` | Index des nächsten Befehls (Harvard: Programm liegt getrennt vom Datenspeicher) |
| Taktzähler | reine Zahl, wird vorwärts erhöht und rückwärts verringert, **kein Verlauf** |

### 6.2 Wie Rückwärtslaufen ohne Log funktioniert
**Daten:** Jeder Befehl hat eine exakte Umkehrung, z. B. `ADD`↔`SUB`, `ROL`↔`ROR`, `MULI k`↔`MULI k⁻¹`.
Selbstinvers sind `XOR`, `SWAP`, `NOT`, `NEG`, `MEM_SWAP` und `FEISTEL`. Damit das gilt, verbietet der
Assembler Fälle wie `ADD R1, R1` (2·x lässt sich mod 2⁶⁴ nicht eindeutig zurückrechnen) oder `MULI` mit
gerader Konstante.

**Kontrollfluss:** Das ist der schwierige Teil. Wer an Befehl *n* steht, kann von *n−1* gekommen sein oder
per Sprung. Die Chronos-VM löst das mit **Sprungpaaren**:

```
loop:  LBL_PAIR R12, R15        ; Ziel. Rückwärts gilt: R12 ≠ R15 ⇒ wir kamen per Sprung
       …
       ADDI R12, 1
       JNE_PAIR R12, R9, loop   ; springt, wenn R12 ≠ R9
```
- Jedes `JNE_PAIR` zeigt auf **genau ein** `LBL_PAIR` und umgekehrt. Der Assembler prüft das.
- **Rückwärts:** Steht der PC auf einem `LBL_PAIR`, dessen Bedingung wahr ist, war der Vorgänger der
  Partner-Sprung. Sonst war es `PC − 1`.
- **Umkehrbarkeits-Wächter vorwärts:** Kommt man per Sprung an, *muss* die LBL-Bedingung wahr sein. Kommt man
  per Durchlauf an, *muss* sie falsch sein. Ein Verstoß stoppt die VM mit Fehlermeldung und Zeilennummer,
  denn der Rückweg wäre sonst mehrdeutig.
- **Schleifenzähler zurücksetzen** geht umkehrbar: Nach der Schleife ist der Zähler bekannt (= Grenze),
  also macht `SUB R11, R8` ihn wieder 0, ohne Information zu verlieren.

**R_SILICON:** `ENTROPY_INJECT Rd` macht `Rd ^= RS` und danach `RS = xorshift64(RS)`. xorshift64
(13/7/17) ist bijektiv. Rückwärts wird zuerst `RS` mit der inversen Funktion zurückgerechnet, dann
`Rd ^= RS`. Deshalb lässt sich auch ein Programm voller „Zufall“ exakt zurückspulen.

### 6.3 Assembler
- Kommentare mit `;` oder `#`. In Zeichenketten bleiben sie erhalten.
- Labels `name:`, auch mehrere pro Zeile. Groß- und Kleinschreibung egal.
- Zahlen: dezimal, `0x…`, `0b…`, negativ (Zweierkomplement), `_` als Trenner, optional `#`.
- Direktiven zur Speicher-Initialisierung: `.ascii ADDR "Text"` (Escapes `\n \t \0 \\ \" \xHH`),
  `.hex ADDR AABBCC…`, `.u64 ADDR WERT`.
- Max. 8.192 Befehle, 128 KB Quelltext. Ein `HALT` wird bei Bedarf automatisch angehängt.
- Fehlermeldungen sind deutsch, mit Zeilennummer, und erklären *warum* etwas nicht umkehrbar wäre.

### 6.4 Länge und Sicherheit beim Laden
Nach dem Assemblieren läuft der Server das Programm einmal bis `HALT` (max. 2 Mio. Takte) und spult es
sofort wieder zurück. Das liefert die Länge für den Scrubber und **prüft nebenbei die Umkehrbarkeit**:
Stimmt der SHA-256 des Zustands danach nicht exakt mit dem Ausgangszustand überein, wird das Programm
abgelehnt.

### 6.5 Selbsttest beim Start
1. 10.000 Zufallswerte: `xorshift⁻¹(xorshift(x)) = x` und `k · k⁻¹ = 1 mod 2⁶⁴`.
2. Ein Testprogramm, das **jeden** Befehl verwendet, mit verschachtelten Schleifen:
   SHA-256(Start) → **100.000 Takte vorwärts** → SHA-256(Mitte) muss anders sein →
   **100.000 Takte rückwärts** → SHA-256(Ende) muss **identisch** mit dem Start sein.
3. Alle drei Beispielprogramme bis `HALT` und zurück, jeweils mit Hash-Vergleich.

Die drei Hashes stehen im Log, im Selbsttest-Badge (Tooltip) und in der Fußzeile.

### 6.6 Beispielprogramme
| Programm | Takte | Zeigt |
|---|---|---|
| Fibonacci-Pendel | 632 | `(a, b) → (b, a+b)` nur aus `ADD` und `SWAP`, Werte per `MEM_XOR` in den Speicher |
| Feistel-Chiffre | 252 | 16 Runden über „AETHER-CORE: Zeit ist umkehrbar!“. Es gibt keine Entschlüsselungsroutine, Zurückspulen *ist* Entschlüsseln |
| Silicon-Chaos-Mixer | 114.690 | `ENTROPY_INJECT`, `MULI`, Rotationen und Speicher-Streuung, die Heatmap füllt sich |

---

## 7. Fusion – Silicon-Seeded Reversible Execution

Der Server erzeugt für den eingegebenen Text ein Programm (`fusion_source`):

```
.hex 0x0000 <Klartext, auf 16-Byte-Blöcke aufgefüllt>
        ENTROPY_INJECT R13     ; Schlüssel-Hälfte 1 <- R_SILICON
        ENTROPY_INJECT R14     ; Schlüssel-Hälfte 2 <- R_SILICON
        XORI R9, <Blöcke>
        XORI R8, <Runden>
block:  LBL_PAIR R12, R15
        MEM_SWAP R1, R10       ; L laden (Speicher wird 0)
        ADDI R10, 8
        MEM_SWAP R2, R10       ; R laden
        ENTROPY_INJECT R13     ; Blockschlüssel weiterdrehen
round:  LBL_PAIR R11, R15
        XOR R13, R11           ; Rundenschlüssel K ^ i
        FEISTEL R1, R2, R13    ; L ^= F(R, K ^ i)
        XOR R13, R11
        SWAP R1, R2
        ADDI R11, 1
        JNE_PAIR R11, R8, round
        SUB R11, R8
        XOR R1, R14            ; Whitening
        … L/R zurückschreiben, nächster Block …
```
- **Länge:** `4 + Blöcke · (13 + 7 · Runden)` Takte. Die Rundenzahl wird so gewählt, dass ≈ 50.000 Takte
  herauskommen (Beispiel: 59 Byte → 4 Blöcke × 1.783 Runden = 49.980 Takte).
- **Rundenfunktion** `F(x, k)`: SplitMix64-artiges Mischen von `x ⊕ k`, Rotation, `+ k`. F selbst ist
  *nicht* umkehrbar, die Feistel-Struktur ist es trotzdem.
- **Warum Zurückspulen den Klartext ergibt:** Der Schlüssel steckt im VM-Zustand (R13, R14, R_SILICON).
  Die VM wendet jede Operation invers an. Eine separate Entschlüsselungsroutine existiert nicht.
- Beim Zurückspulen sieht man die Blöcke **von hinten nach vorn** wieder grün werden. Kacheln, die kurz als
  `·` erscheinen, sind Daten, die gerade per `MEM_SWAP` in R1/R2 liegen.

---

## 8. Befehlssatz-Referenz

`Rd` = R0–R15 (Ziel), `Rs`/`Rx`/`Rk`/`Ra` = R0–R15 oder `RS`, `k` = Konstante.

| Befehl | Wirkung vorwärts | Umkehrung | Bedingung |
|---|---|---|---|
| `NOP` | – | – | |
| `HALT` | Ende | – | wird automatisch angehängt |
| `ADD Rd, Rs` | Rd += Rs | Rd −= Rs | Rd ≠ Rs |
| `SUB Rd, Rs` | Rd −= Rs | Rd += Rs | Rd ≠ Rs |
| `XOR Rd, Rs` | Rd ^= Rs | selbstinvers | Rd ≠ Rs |
| `SWAP Ra, Rb` | Ra ↔ Rb | selbstinvers | beide R0–R15, verschieden |
| `ADDI/SUBI Rd, k` | Rd ±= k | ∓ | |
| `XORI Rd, k` | Rd ^= k | selbstinvers | |
| `MULI Rd, k` | Rd ·= k mod 2⁶⁴ | Rd ·= k⁻¹ | k ungerade |
| `ROL/ROR Rd, k` | Rotation um k mod 64 | Gegenrichtung | |
| `ROLR/RORR Rd, Rs` | Rotation um Rs mod 64 | Gegenrichtung | Rd ≠ Rs |
| `NOT Rd` / `NEG Rd` | ~Rd / −Rd | selbstinvers | |
| `MEM_XOR Rv, Ra` | mem[Ra] ^= Rv | selbstinvers | |
| `MEM_ADD/MEM_SUB Rv, Ra` | mem[Ra] ±= Rv | ∓ | |
| `MEM_SWAP Rd, Ra` | Rd ↔ mem[Ra] | selbstinvers | Rd ≠ Ra |
| `FEISTEL Rd, Rx, Rk` | Rd ^= F(Rx, Rk) | selbstinvers | Rd ∉ {Rx, Rk} |
| `ENTROPY_INJECT Rd` | Rd ^= RS; RS ← xs(RS) | RS ← xs⁻¹(RS); Rd ^= RS | |
| `label: LBL_PAIR Ra, Rb` | – (Sprungziel) | Ra ≠ Rb ⇒ Vorgänger = Partner-JNE | genau ein Partner |
| `JNE_PAIR Ra, Rb, label` | springt, wenn Ra ≠ Rb | – | Ziel muss LBL_PAIR sein |

---

## 9. Web-Server und WebSocket-Protokoll

### HTTP
| Pfad | Inhalt |
|---|---|
| `/` | `index.html` |
| `/app.js`, `/style.css`, `/favicon.svg` | Frontend |
| `/healthz` | `{"ok":true,"selftest":true,"clients":N}` |
| `/ws` | WebSocket-Upgrade |

Nur GET und HEAD. Ausgeliefert werden ausschließlich diese vier Dateien aus einer festen Liste, deshalb ist
Path-Traversal nicht möglich. Header: strikte CSP, `nosniff`, `frame-ancestors 'none'`, `no-cache`.

### WebSocket (`/ws`)
Pro Verbindung gibt es eine eigene Sitzung mit eigener VM. Der Server verwendet eine eigene RFC-6455-
Implementierung: maskierte Client-Frames, Fragmentierung, Ping/Pong, Close.

**Client → Server** (Text, erste Zeile = Befehl, Rest = Nutzlast):

| Befehl | Wirkung |
|---|---|
| `TAB chaos\|vm\|fusion` | aktive Ansicht. `chaos` abonniert die Oszilloskop-Daten |
| `RNG n` | n Zufallsbytes (1–4096) |
| `VENC\n<Text>` / `VDEC\n<Base64>` | Vault |
| `ASM\n<Quelltext>` | assemblieren, mit frischem Silicon-Seed laden, Länge messen |
| `STEP ±n` | n Takte vor oder zurück (max. ±2.000.000) |
| `SEEK t` | zu Takt t springen (0 … Länge) |
| `FUSION\n<Text>` | Fusion-Programm erzeugen und laden |

**Server → Client** (JSON, Feld `t`):

| `t` | Inhalt |
|---|---|
| `hello` | Beispiele, Fingerprint, Pinning, TSC-Frequenz, Selbsttest-Hashes, Vault-Key-ID, Limits |
| `chaos` | **30 FPS**: Jitter-Samples, Race-Zähler, Shannon-Werte, Rate, Pool (nur Tab 01) |
| `stat` | 5 Hz: Rate, Entropie, Pool, Clients (andere Tabs) |
| `vm` | höchstens 30 FPS bei Änderung: PC, Zeile, Takt, Länge, HALT/Fehler, 17 Register (Hex), Heatmap (1024 B, Base64), erste 512 B Speicher |
| `asm` / `fusion` | Ergebnis bzw. Fehler mit Zeile, Seed, Länge, ggf. generierter Quelltext |
| `rng` / `venc` / `vdec` | Ergebnisse |

64-Bit-Werte werden als Hex-Strings übertragen, weil JavaScript-Zahlen nur 53 Bit genau sind.

---

## 10. Installation und Betrieb

### Voraussetzungen
- Linux, x86-64 oder ARM64, mindestens 2 CPUs empfohlen
- Docker + Docker Compose **oder** g++ ≥ 11 / clang ≥ 14, CMake ≥ 3.20, OpenSSL ≥ 1.1.1 (für SHA3)

### Variante A: Docker (so läuft es auf phillipf.isroot.in)
```bash
cd /root/phillfun
mkdir -p data && chown 10001 data && chmod 700 data    # Seed-Verzeichnis für den Container-Nutzer
docker compose up -d --build                           # Container "aether-core" auf 127.0.0.1:5100
docker logs -f aether-core                             # Fingerprint, Selbsttest-Hashes, Key-ID
curl -s localhost:5100/healthz
```
Der Container läuft als unprivilegierter Nutzer (UID 10001), mit `network_mode: host`, `restart:
unless-stopped` und braucht **keine** zusätzlichen Capabilities.

### Variante B: nativ
```bash
sudo apt install build-essential cmake libssl-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
AETHER_WEB=./web AETHER_DATA=./data ./build/aether-core
```

### Umgebungsvariablen
| Variable | Standard | Bedeutung |
|---|---|---|
| `AETHER_HOST` | `127.0.0.1` | Bind-Adresse (nur lokal, Caddy davor) |
| `AETHER_PORT` | `5100` | Port |
| `AETHER_WEB` | `./web` | Verzeichnis der Frontend-Dateien |
| `AETHER_DATA` | `./data` | Verzeichnis für `vault.seed` |

### Reverse Proxy (Caddy, `/opt/caddy/Caddyfile`)
```
phillipf.isroot.in {
	encode gzip zstd
	header {
		Strict-Transport-Security "max-age=31536000"
		-Server
	}
	reverse_proxy 127.0.0.1:5100 {
		flush_interval -1
	}
}
```
```bash
docker exec caddy caddy validate --config /etc/caddy/Caddyfile --adapter caddyfile
docker exec caddy caddy reload   --config /etc/caddy/Caddyfile --adapter caddyfile
```
- Caddy holt das TLS-Zertifikat automatisch und leitet WebSocket-Upgrades ohne Zusatzkonfiguration weiter.
- `flush_interval -1` verhindert Pufferung des Telemetrie-Streams.
- Der `Host`-Header muss unverändert durchgereicht werden (Caddy-Standard), sonst greift der Origin-Schutz.

**Hinter Cloudflare** (orange Wolke): SSL/TLS-Modus „Full (strict)“, WebSockets aktiviert lassen
(Standard).

### Alltag
```bash
docker compose restart                 # Neustart (Selbsttest läuft erneut)
docker compose up -d --build           # nach Codeänderungen
docker compose down                    # stoppen
docker stats aether-core               # CPU/RAM
```
**Backup:** Nur `data/vault.seed` ist wichtig. Ohne diese Datei sind alte Vault-Blöcke für immer
unlesbar. Alles andere entsteht beim Start neu.

---

## 11. Tests und Messergebnisse

Gemessen auf dem Produktionsserver: Intel Xeon E5-2697 v4, 6 vCPUs unter KVM.

| Prüfung | Ergebnis |
|---|---|
| Selbsttest 100k ⇄ | SHA-256 Start = Ende, ≈ 9 ms |
| Telemetrie-Rate | 30,0 FPS |
| Fusion vor + zurück in 5.000er-Schritten | Klartext bitgenau |
| Vault mit UTF-8, Emoji, `<script>` | identisch zurück, manipulierter Block abgelehnt |
| Assembler-Ablehnungen | `ADD R1,R1`, gerades `MULI`, fehlendes Label, Wächter-Verstoß |
| WebSocket von fremder Origin | 403 (eigene Origin: 101) |
| Ausgabe 1 MB TRNG | Einsen 0,5003 · Chi² 259 (erw. ≈ 255) · Shannon 7,9998 bit/Byte · serielle Korrelation +0,0008 · zlib 100,03 % · Runs-Test unauffällig |
| Rohentropie | ≈ 0,67 bit/bit (Roh), ≈ 0,9996 (nach Von-Neumann) |
| Durchsatz | ≈ 10–15 KB/s konditionierte Ausgabe |
| Ressourcen | ~13 % eines Kerns im Mittel, ~1,6 MB RAM |
| Fingerprint über Neustarts | Silicon-ID stabil, Timing-Signatur **wechselt** (Stabilität 75 %) |

Ausführung der Prüfungen:
```bash
docker logs aether-core | grep chronos          # Selbsttest-Hashes
curl -s https://phillipf.isroot.in/healthz
```

---

## 12. Designentscheidungen – warum so und nicht anders

**Ein einziger C++20-Daemon statt Daemon + Node-Gateway.**
Weniger bewegliche Teile, keine zweite Laufzeitumgebung und keine Zwischen-Pipe, die Latenz oder Fehler
einbringt. Die Telemetrie kommt direkt aus dem Speicher des Harvesters. Die einzige Abhängigkeit ist
OpenSSL, wegen geprüfter Implementierungen von SHA3 und AES-GCM. Krypto selbst zu schreiben wäre hier der
falsche Ehrgeiz.

**Eigener HTTP/WebSocket-Server.**
Das Protokoll ist klein (statische Dateien + ein WebSocket-Endpunkt). Thread pro Verbindung und blockierende
Sockets sind bei max. 64 Verbindungen einfach und robust. Schreibzugriffe laufen über einen Mutex pro Client,
`alive` wird *unter* dem Lock geprüft, damit nie auf einen bereits geschlossenen Dateideskriptor geschrieben
wird.

**Fingerprint vor dem Start der Racer.**
Die Racer belasten genau die Kerne, auf denen die Ping-Pong-Latenz gemessen wird. Liefen sie schon, wäre das
Timing-Profil verfälscht.

**Zwei Fingerprints statt einer „PUF“.**
Software kann keine Fertigungsstreuung messen (siehe 13). Statt etwas vorzutäuschen, zeigt das Labor beide
Seiten des Zielkonflikts: stabil, aber nicht einzigartig (Silicon-ID) gegen eher einzigartig, aber instabil
(Timing-Signatur, mit gemessener Stabilität).

**Vault-Schlüssel = Silicon-ID + Seed.**
Ein Schlüssel nur aus der CPU-Kennung wäre für jeden mit demselben CPU-Modell nachrechenbar, also keine
Verschlüsselung. Ein Schlüssel aus der Timing-Signatur würde sich beim nächsten Neustart ändern, und alle
Daten wären verloren. Die Kombination bindet den Block an Hardware *und* Installation, und der Schlüssel
selbst liegt nie auf der Platte.

**`R_SILICON` nur am Anfang mit Entropie füllen.**
Würde das Register bei jedem Lesen frische Entropie liefern, käme Information hinzu, die rückwärts fehlt.
Umkehrbar wäre das nur mit einem Log, und genau das verbietet Zero-History. Darum gibt es einen echten
Zufallsstartwert und danach eine bijektive Weiterentwicklung.

**Sprungpaare statt freier Sprünge.**
Ein beliebiges `JMP` macht den Vorgänger eines Befehls mehrdeutig. Paarweise Sprünge mit einer Bedingung am
Ziel sind die minimale Ergänzung, die den Rückweg eindeutig macht. Die Idee ist an reversible Sprachen und
Architekturen wie Janus und Pendulum angelehnt. Der Wächter fängt Programme ab, die die Regel verletzen,
statt still falsch zu rechnen.

**Längenmessung = Umkehrbarkeitsbeweis.**
Jedes geladene Programm wird einmal komplett vor- und zurückgerechnet und per Hash verglichen. Kosten: wenige
Millisekunden. Gewinn: Der Scrubber kennt seine Länge, und ein nicht umkehrbares Programm kommt gar nicht erst
bis zum Nutzer.

**Eine VM pro Verbindung.**
Besucher stören sich nicht gegenseitig. Der Harvester ist dagegen bewusst global, es gibt ja nur ein Silizium.

**Schonbetrieb des Harvesters.**
Der Server betreibt auch Mail und andere Dienste. Dauerhaft zwei Kerne zu 100 % zu belegen, wäre
rücksichtslos. Deshalb laufen die Racer in Bursts und nur bei Bedarf.

**Vanilla JS + Canvas.**
Kein Build-Schritt, kein Framework, kein CDN. Die Seite lädt rund 50 KB, und alles läuft unter einer
strikten CSP ohne Inline-Skripte. Serverdaten werden ausschließlich per `textContent` eingesetzt.

---

## 13. Ehrliche Grenzen

- **Kein Ersatz für `/dev/urandom`.** Der Harvester ist ein Experiment. Für Schlüssel in Produktion gehört
  das Betriebssystem-RNG verwendet, das zahlreiche geprüfte Quellen kombiniert.
- **Die Statistik der Ausgabe beweist nichts über die Quelle.** SHA3-512 macht aus *jeder* Eingabe
  zufällig aussehende Bytes, auch aus einem Zähler. Aussagekräftig sind die Rohwerte (≈ 0,67 bit/bit) und
  der Jitter im Oszilloskop. Von-Neumann setzt zudem unabhängige Bits voraus, was bei Timing-Daten nur
  näherungsweise gilt. Das ist einer der Gründe für die konservative 4:1-Verdichtung.
- **Virtualisierung.** Unter KVM misst `rdtsc` auch Effekte des Hypervisors und anderer VMs. Die
  Entropie ist echt, stammt aber nicht nur aus „unserem“ Silizium.
- **Keine echte PUF.** Echte PUFs (SRAM-Startwerte, Ring-Oszillatoren, Arbiter) sind Schaltungen auf dem
  Chip. Aus dem Userspace gibt es keinen Zugriff auf Fertigungsstreuung. Die Silicon-ID ist für alle CPUs
  desselben Modells mit gleicher Konfiguration gleich. Die Timing-Signatur ändert sich nachweislich zwischen
  Neustarts.
- **Vault-Bindung.** Gebunden ist an CPU-Modell/-Konfiguration *plus* `vault.seed`. Wer beides kopiert,
  kann entschlüsseln. Ein CPU-Wechsel (z. B. VM-Migration auf andere Hardware) oder ein verlorener Seed
  macht alte Blöcke unlesbar.
- **„Verschlüsselung“ der Chronos-VM.** Die Feistel-Chiffre der Fusion ist eine Demonstration der
  Umkehrbarkeit, kein geprüftes Kryptoverfahren.
- **Umkehrbarkeit gilt innerhalb der VM.** Der Server erhält sie per Konstruktion und Prüfung. Physikalisch
  verbraucht die reale CPU, auf der die VM läuft, natürlich weiterhin Energie. Landauers Grenze wird hier
  illustriert, nicht unterlaufen.
- **Flüchtige Sitzungen.** VM-Zustände leben nur so lange wie die WebSocket-Verbindung.

---

## 14. Sicherheit

| Maßnahme | Umsetzung |
|---|---|
| Netzwerk | Daemon lauscht nur auf `127.0.0.1`, öffentlich nur über Caddy mit TLS |
| Rechte | Container als UID 10001, keine Capabilities, Seed-Datei `0600` |
| Cross-Site-WebSocket-Hijacking | `Origin` muss zum `Host` passen, sonst 403 |
| Eingabegrenzen | Nachricht ≤ 256 KB, Quelltext ≤ 128 KB, ≤ 8.192 Befehle, Fusion-Text ≤ 256 B, Vault ≤ 16 KB, RNG ≤ 4 KB, Schritte ≤ 2 Mio. |
| Flutschutz | ≤ 300 Nachrichten/s pro Verbindung, ≤ 64 gleichzeitige Verbindungen |
| Langsame Clients | Sende-Timeout 2 s, danach wird die Verbindung getrennt |
| XSS | strikte CSP ohne Inline-Skripte, JSON-Strings UTF-8-bereinigt und `<` escaped, Frontend nutzt nur `textContent` |
| Statische Dateien | feste Liste von vier Dateien, kein Dateisystemzugriff anhand des Pfads |
| Schlüsselmaterial | Vault-Schlüssel nur kurzzeitig im RAM und danach überschrieben. Angezeigt wird nur eine Key-ID |
| Integrität | AES-GCM-Tag, jede Manipulation wird erkannt |

---

## 15. Fehlersuche

| Symptom | Ursache / Lösung |
|---|---|
| Container startet nicht, Log endet mit „Selbsttest fehlgeschlagen“ | VM-Code verändert und nicht mehr umkehrbar. Die Meldung nennt die Stelle. Absichtlich kein Start |
| `LINK` bleibt rot | Daemon läuft nicht (`docker ps`), Caddy nicht neu geladen, oder Proxy verändert den `Host`-Header (Origin-Schutz → 403) |
| „Racer ungepinnt (Fallback)“ | Affinität im Container eingeschränkt (z. B. `cpuset`). Funktioniert trotzdem, nur mit anderem Jitter |
| „nur eine CPU verfügbar“ | Container/VM mit 1 CPU. Die Rennen laufen dann zeitgeteilt |
| Vault: „Authentifizierung fehlgeschlagen“ | anderer Prozessor, neue/verlorene `vault.seed` oder veränderter Block |
| `[vault] WARNUNG … nicht schreibbar` | `data/` gehört nicht UID 10001 → `chown 10001 data` |
| Assembler: „LBL_PAIR ohne zugehöriges JNE_PAIR“ | Jedes Ziel braucht genau einen Sprung, siehe 6.2 |
| VM: „Umkehrbarkeit verletzt (Zeile n)“ | Programm erreicht ein `LBL_PAIR` auf dem falschen Weg. Bedingung am Label anpassen (meist Zähler vor der Schleife nicht 0) |
| Scrubber springt nicht bis zum Ende | Programm ist länger als 2 Mio. Takte („gekappt“). Mit `+10.000` weiterlaufen |

---

## 16. Projektstruktur

```
/root/phillfun
├── CMakeLists.txt          C++20, -Wall -Wextra -Wpedantic, OpenSSL::Crypto, Threads
├── Dockerfile              Multi-Stage (alpine:3.20): Build → schlankes Laufzeit-Image
├── docker-compose.yml      Container "aether-core", host-Netz, Volume ./data
├── README.md               dieses Dokument
├── src/
│   ├── main.cpp            Startsequenz, Signale, Umgebungsvariablen
│   ├── chaos.hpp/.cpp      Harvester, Fingerprint, Vault                     (~840 Zeilen)
│   ├── chronos.hpp/.cpp    VM, Assembler, Beispiele, Selbsttest, Fusion      (~1020 Zeilen)
│   ├── server.hpp/.cpp     HTTP, WebSocket, Sitzungen, Telemetrie            (~780 Zeilen)
│   └── crypto.hpp/.cpp     OpenSSL-Hülle                                     (~170 Zeilen)
├── web/
│   ├── index.html          drei Tabs, Panels
│   ├── app.js              WebSocket-Client, Canvas-Oszilloskop, Editor, Scrubber, Fusion-Ansicht
│   ├── style.css           Oszilloskop-/Terminal-Design, responsiv
│   └── favicon.svg
└── data/
    └── vault.seed          32 Byte, entsteht beim ersten Start (nicht ins Git!)
```

---

## 17. Weiterführende Begriffe

Zum Nachlesen und Weiterbauen:

- **Landauer-Prinzip** (R. Landauer, 1961): Das Löschen eines Bits kostet mindestens *kT·ln 2* Energie.
- **Reversibles Rechnen** (C. H. Bennett, 1973): Jede Berechnung lässt sich umkehrbar ausführen, Stichwort
  „Bennett-Trick“ (berechnen, kopieren, zurückrechnen).
- **Janus** (reversible Programmiersprache) und **Pendulum** (reversible Prozessorarchitektur, MIT):
  Vorbilder für Sprungpaare mit Bedingung am Ziel.
- **Feistel-Netz** (H. Feistel, Lucifer/DES): umkehrbar trotz nicht umkehrbarer Rundenfunktion.
- **Von-Neumann-Extraktor** (J. von Neumann, 1951).
- **CPU-Jitter-Entropie**, z. B. das „jitterentropy“-Projekt im Linux-Kernel.
- **NIST SP 800-90B**: Methoden zur Bewertung von Entropiequellen, der nächste Schritt für eine echte
  Validierung der Rohquelle.
- **PUF** (Physically Unclonable Functions): SRAM-PUF, Ring-Oszillator-PUF, Arbiter-PUF.

---

*AETHER-CORE – phillipf.isroot.in*
