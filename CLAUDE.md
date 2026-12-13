# sv3eth – nätverksdrivrutin (XIF) för SuperVidel 3 under FreeMiNT

Den här filen sammanfattar felsökningen hittills, så att arbetet kan fortsätta
utan att allt behöver förklaras igen. Svara på svenska.

## Projekt och hårdvara

- Fork av `freemint/freemint`. Drivrutinen ligger i `sys/sockets/xif/sv3eth/sv3eth.c`
  och byggs till `sv3eth.xif`. Gränssnittet heter `en0`.
- Dator: Atari Falcon030 med CT60 (68060), FreeMiNT 1.19, MintNet (`inet4.xdd`).
- Nätverkshårdvara: SuperVidel 3 med Zynq 7020. Ethernet går till ARM-sidan
  (PetaLinux). Paket utväxlas med 68060 via en mailbox i FPGA:n och
  paketbuffertar i FPGA:ns DDR (`PS_DMA_BASE` = `0x9F000000`, 64 RX- och
  64 TX-slottar à 2 KB).
- Mailboxens `len_fifo`: övre 16 bitar = slot-index, nedre 16 bitar = längd.
  Längd `0xFFFF` betyder ACK (TX-slot ledig / RX-slot kvitterad).
- CT60:ns boot-flash mappar `0x80000000`–`0xBFFFFFFF` som no cache / no burst.
  FPGA:ns bussgränssnitt klarar burst om fyra 32-bitsord (MOVE16).
- Reset av Falcon (reset-knappen) nollställer FPGA-logiken i 90 MHz-domänen
  men **inte** mailboxarna, som ligger i ARM-sidans 200 MHz-resetdomän.
  PetaLinux fortsätter köra vid Falcon-reset.
- Bygge: 
  - Miljö: Cygwin64 på Windows 10. Repot ligger i `~/gitrepos/freemint`.
  - Bygg från `~/gitrepos/freemint/sys/sockets/xif/sv3eth` med `make`.
  - Resultat: `.compile_060/sv3eth.xif`.
  - Överföring till och från Falcon: `ftp` i Cygwin. Inloggningsuppgifter
    finns i `~/.netrc`, aldrig i repot.
  - Sökvägen på falcon där `sv3eth.xif` ska läggas är `/c/mint/1-19-cur/ct60/`.
    Det är kanske lämpligt att döpa om den förra aktiva sv3eth.xif till `sv3ethXX.xix`
    där XX är ett tvåsiffrigt löpnummer, och xix är en inaktiv drivrutin. Det får bara
    finnas en aktiv XIF-drivare som kommunicerar med SV3 nätverkshårdvaran.

## Symptom

- Med minnesskydd på: förr eller senare "Operating system has been killed.
  You must reboot your system." Ibland efter en timme, ibland efter några minuter.
- Även (troligen med minnesskydd av) en gång:
  `pid 94 (conholio060): system stack not in proc structure` /
  `FATAL ERROR. You must reboot the system.`
  Det är FreeMiNT-kärnans kontroll (troligen i `sys/proc.c` kring `sleep()`)
  av att processens sparade supervisor-stackpekare ligger inom dess kärnstack.
  Processen som nämns är bara den som var aktuell, inte nödvändigtvis boven.
  Kontrollen görs oavsett minnesskydd.
- Kraschar inträffade först bara när datorn stått orörd. Med urkopplad
  nätverkskabel: ingen krasch på över två timmar.
- 2026-09-29: första kraschen under aktiv användning. Drivrutinen från 27/9
  (med `c_conws` kvar i TX-vägen) var laddad. Via `curl` från Cygwin
  gjordes en FTP-session: listning och RNFR/RNTO av `sv3eth.xif` till
  `sv3eth21.xix` (gick igenom helt). Några sekunder efter att sessionen var
  klar kom "Operating system has been killed", när fönstret i GUI:t
  uppdaterades med musen. Alltså inte under själva överföringen.
- "Operating system has been killed" visar aldrig adress, PC eller
  registerdump. Förklaring: se "Om Operating system killed" nedan.
- 2026-09-29 20:47–21:55: krasch med drivrutinen utan `c_conws`. Alla nya
  räknare var 0 och `out-errors` 0. Krasch efter cirka 20 300 paket in och
  10 700 ut, vid lugn tomgångstrafik (2–5 paket/s). `in-errors` gick från
  356 till 409 och ökade bara under en trafiktopp (upp till ~100 paket/s),
  när användaren surfade och laddade ner en fil på några MB på Falcon.
- Det finns ingen skärmsläckare på Falcon.
- 2026-09-30: `pid 98 (conholio060): system stack not in proc structure`
  med drivrutinen med uppdelade RX-räknare, minnesskydd **på**, efter
  enbart reset-knapp (PetaLinux igång). Ingen logg från den körningen.
  Före kraschen: `rx_if_input_fail` 272 direkt efter start (= `in-errors`),
  övriga räknare 0. `out-errors` som inte syns i drivrutinens räknare kommer
  från `arp_free()` (`sys/sockets/inet4/arp.c:178`), alltså paket som
  kastas när ARP inte besvaras. Normalt beteende.

- 2026-10-01: första kraschen i konsolläge (utan XaAES), debugnivå 1,
  minnesskydd på, kort efter att `sv3log.sh` startats och några `ls`/`ifconfig`:
  `pid 0 (MiNT): MEMORY VIOLATION: type=hardware RW=?? AA=0 PC=20E08A80 BP=108AFBC`
  följt av "Operating system killed". AA=0 tyder på NULL-pekare. BP är
  kärnans basepage (~`0x0108B000`), så PC ligger högt i FastRAM där moduler
  laddas. Nästa steg: slå upp PC mot `sv3eth.xif` med hjälp av
  funktionsadresserna som `driver_init()` skriver vid start (`/kern/bootlog`
  eller "Write boot log" i bootmenyn → `/c/mint/1-19-cur/boot.log`).
  I en omlänkad fil med symboler ligger `init` på `0xE4`, `sv3eth_open` på
  `0x112` och `_etext` på `0x1650`.
- **Uppslaget (2026-10-01):** `boot.log` från samma uppstart gav
  `sv3eth_open 0x20E08866` m.fl. Alla sju adresser stämmer med drivrutinen på
  `0x20E08754`. PC `0x20E08A80` = offset `0x32C` i `sv3eth_output`,
  instruktionen direkt **efter** `move.l d0,0x80013000`, alltså skrivningen
  `mbox0.stat_ctrl &= ~MBOX_STAT_RX_LFIFO_IE` (sv3eth.c:383). 68060
  rapporterar bussfel på skrivningar via store-bufferten i efterhand, med PC
  på nästa instruktion. Instruktionen på `0x32C` läser bara RAM.
  `type=hardware`, `RW=??`, `AA=0` passar ett sådant fördröjt skrivbussfel.
  Troligen **ingen NULL-pekare**.
- **Slutsats (trolig):** en mailboxåtkomst (`0x80013000`) får ibland bussfel
  (TEA/timeout). Med pid 0 aktuell ger det "Operating system killed". Annars
  får aktuell process `SIGBUS`, och om bussfelet sker i ISR:en eller i
  `if_doinput()` på `if.c`:s statiska stack ger signalleveransen
  "system stack not in proc structure". Förklarar båda kraschtyperna och att
  nätverkstrafik krävs.
- Funktionsadresser vid denna uppstart: open `0x20E08866`, close `0x20E088A4`,
  output `0x20E08A28`, ioctl `0x20E08E6A`, config `0x20E08C68`,
  send_packet `0x20E088D4`, service `0x20E08FEA`. CT60 har 512 MB FastRAM.
  Omlänkning med symboler: samma länkkommando som Makefile men utan `-s`,
  sedan `m68k-atari-mint-nm -n` och `objdump -d`.

- Kraschen i konsolläge kom efter högst ~10 minuter.
- **TEA (2026-10-02):** FPGA:ns VHDL driver inte TEA, och CT60:ns TEA från
  expansionskontakten är inte routad på SuperVidel-kortet. Det är tillåtet
  (slavar kan avsluta med enbart TA). Bussfelet kommer alltså troligen från
  CT60:ns egen timeout-logik, som drar TEA när ingen TA kommer i tid. Trolig
  orsak: FPGA:n svarar ibland inte med TA i tid eller alls (missad TS vid
  asynkron sampling, handskakning mot ARM-sidans 200 MHz-domän för
  mailboxregistren, eller arbitrering). Förslag: fristående stresstest under
  TOS som skriver/läser `0x80013000` i loop, för att framkalla bussfelet utan
  nätverk.

- **IACK-hypotesen (2026-10-02, trolig):** `stat_ctrl` ligger i CT60-domänen,
  så skrivningen i sig bör vara snabb. Men `sv3eth_output` **stängde av** IE
  med avbrott påslagna i CPU:n. Om FPGA:n just dragit IRQ6 tar 68060
  avbrottet efter skrivningen (sparad PC = nästa instruktion = `0x32C`),
  men när IACK-cykeln körs har FPGA:n släppt IRQ6. Ingen svarar med TA,
  CT60:ns timeout drar TEA och det blir bussfel. Passar PC, `AA=0`,
  `RW=??` och slumpmässigheten.
  **Bekräftat i VHDL (2026-10-08):** `zturn_bus_interface.vhd` svarar bara på
  IACK nivå 6 om `int_interrupt_total_p = '1'` just då (rad ~799), annars
  ingen TA.
- **Åtgärd (2026-10-02):** i `sv3eth_output` ersätts IE-växlingen med
  `sr = spl7(); send_packet(...); spl(sr);` (kräver `#include "mint/asm.h"`),
  samma mönster som `lance.c`. Byggd, 5 926 byte. Föregående version sparas
  som `sv3eth23.xix`. ISR:ens egen `stat_ctrl = 0` sker på nivå 6 och är
  därför säker.
- **Resultat (2026-10-02):** i konsolläge 3 timmar utan krasch (32k paket in,
  13k ut), mot högst 10 minuter före ändringen. FTP av en 3 MB zip från
  Falcon till PC: md5sum stämmer, ~1,3 MB/s, alla räknare 0 utom de
  `rx_if_input_fail` som kom vid uppstart.
- **XaAES-test (2026-10-02):** ca 4,5 timmar med XaAES utan krasch, ca 66k
  paket in och 36k ut (förut krasch inom ~1 timme). Kraschen räknas som löst.
- Efter commit `8766d573`: gammal utkommenterad RX-kod borttagen ur
  `sv3eth_service()`, tömningen av mailboxen utbruten till
  `sv3eth_flush_mailbox()` och anropad i både `driver_init()` och
  `sv3eth_open()`, `spl7()` runt IE-avstängningen även i `driver_init()` och
  `sv3eth_close()`, och en fjärde `stats`-rad med antal kastade poster vid
  init och open. Tömningen vid open tog **inte** bort felen vid uppstart
  (24 `rx_if_input_fail` efter första försöket). Texten från `sv3eth_open`
  syns inte i `boot.log`, eftersom `ifconfig en0 up` körs från `/etc/rc`
  efter att bootloggen stängts.
- Commit `22cb297b` (2026-10-03). Därefter: inga fel vid uppstart, och
  flushed = 56 RX både vid init och open. Trolig orsak: ARM-sidans
  Linux-drivrutin fyller sina lediga RX-slottar och väntar, och 8 av 64
  slottar har gått förlorade där (aldrig kvitterade före Falcon-reset eller
  krasch). Tidigare raderade `driver_init` 61. Nästa steg: åtgärda i
  Linux-drivrutinen, t.ex. med ett "Falcon har startat om"-ord från
  `driver_init()` som frigör alla RX-slottar, eller timeout per slot.
- Hastighet: FTP av 16 MB från `/ram/` på Falcon gav 2,59–2,61 MB/s (från
  disk ~1,35 MB/s), så disken var flaskhalsen vid de tidigare mätningarna.

## Linux-drivrutinen på ARM-sidan (sv3mboxdriver)

- Virtuell Ubuntu: `instream@192.168.10.17` (ssh-nyckel `id_ed25519` från
  Cygwin, `-o BatchMode=yes`). Kodträd:
  `/home/instream/SV3_petalinux/SV3_petalinux_2023.1/project-spec/meta-user/recipes-modules/sv3mboxdriver/files/sv3mboxdriver.c`
  (git-repo i `/home/instream/SV3_petalinux`).
- Linux "TX" = Falcon RX. `find_next_free_tx_slot()` sätter
  `tx_psdma_buf_flags[pos]`. Den frigörs bara av ACK från Falcon i
  `sv3mboxdriver_poll()`. Ingen timeout och ingen återställning.
- Mailbox-FIFO-djup 1024 (`pl.dtsi`), så FIFO-overflow är inte orsaken.
- **Trolig orsak till förlorade slottar:** ett ord i CT60-domänens
  hållregister mellan AXI-stream och `len_fifo` försvinner vid Falcon-reset
  (Xilinx-mailboxen nollställs inte). RX-info som tappas kvitteras aldrig.
  **Bekräftat (2026-10-05):** i Vivado-blockschemat sitter AXI4-Stream
  Register Slices på AXIS-bussarna mellan mailboxarna och
  68060-registergränssnittet (90 MHz CT60-domänen, ARM-sidan 200 MHz), och
  de nollställs med `ct60_reset`. De behövdes för att klara timing. Ord i
  dem (och i registergränssnittet) försvinner vid Falcon-reset, i båda
  riktningarna. En Falcon-krasch mellan läsning av `len_fifo` och ACK
  förlorar också en slot, så rättningen görs i mjukvara (handslag med
  `0xFFFEFFFF`, Falcon faller tillbaka på tömning med ACK om svar uteblir).
- **Förslag:** omstartshandslag. `driver_init()` skickar `0xFFFEFFFF`,
  Linux frigör alla TX-slottar och svarar med samma ord, och Falcon kastar
  allt utan ACK tills svaret kommer.
- Andra fynd: `dev_info()` per paket (irq/xmit/poll), en stor
  prestandabroms. `pos` och `len` från mailboxen kontrolleras inte
  (out-of-bounds på `tx_psdma_buf_flags[]` och DMA-området).
- **Committat 2026-10-06 som `9acde04` i Ubuntu-repot (`master`) och
  pushat.** Remote är nu ssh (`git@github.com:instreamnature/SV3_petalinux.git`)
  med en egen nyckel på Ubuntu (`~/.ssh/id_ed25519`). Den tidigare
  https-adressen med token i klartext är borta, och token återkallas på GitHub.
- **Gjort (2026-10-05):** `sv3mboxdriver.c` har
  handslaget (`SV3_RESYNC_WORD` i `poll()`), kontroll av `pos`/`len`,
  `rx_dropped++`, `eth_hw_addr_set()` i `set_mac_address`, och `dev_info`
  per paket bortkommenterade (`queue full` via `net_ratelimit()`). Byggd med
  `petalinux-build -c sv3mboxdriver -x compile` (efter
  `source ~/Petalinux2023.1/settings.sh`). `.ko` hamnar i
  `build/tmp/work/zynq_generic_7z020-xilinx-linux-gnueabi/sv3mboxdriver/1.0-r0/`.
- Modulen är en laddbar modul i rootfs (`CONFIG_sv3mboxdriver=y` i
  `project-spec/configs/rootfs_config`, `KERNEL_MODULE_AUTOLOAD`). På SV3:
  `/lib/modules/6.1.0-xilinx-v2023.1/extra/sv3mboxdriver.ko`. Snabb
  uppdatering: `sudo scp` av `.ko` till SV3 från användarens ssh-session på
  Ubuntu (Claude saknar nyckel till `root@192.168.10.86`). Backup:
  `/home/root/sv3mboxdriver.ko.orig`. Root-hemkatalog på SV3 är `/home/root`.
  **Starta inte om SV3 med `reboot`** (FPGA:n programmeras om och Falcon
  fryser): `shutdown -h now` och strömcykla. Fullt: `petalinux-build` +
  `rsync_rootfs_to_zturn.sh`.
- `dmesg`-meddelandet `queue full, stopping kernel TX queue` innan Falcon
  har startat MiNT är normalt.
- Efter strömcykling men före handslaget: flushed 62/62, alltså 2 slottar
  förlorade redan vid strömpåslaget, i riktningen Linux → Falcon. Orsaken är
  okänd. `RESET`-instruktionen och Ctrl-Alt-Del nollställer **inte**
  FPGA-logiken, bara reset-knappen och strömpåslaget gör det.
- **Resultat handslag (2026-10-05):** `sv3eth.c` med
  `sv3eth_resync_mailbox()` (7 157 byte, föregående som `sv3eth26.xix`).
  Efter reset-knapp: `resync OK, threw away 58 RX`, flushed at init 0 och at
  open **64**, inga in-/out-errors vid uppstart, och `dmesg` visar
  `resync from 060, all TX slots freed`. Hastighet med tyst Linux-modul:
  ~2,6 MB/s från `/ram/`, alltså oförändrad.

## Avbrottsvägen i hårdvaran (spår, ej bekräftat)

SV3 ger avbrott på nivå 6 med egen vektor (201, `0x324`). Falcons MFP ger
också vektoriserade avbrott på nivå 6. ABE-chipet (CPLD på CT60/CT63/CT60e)
sitter mellan moderkortsbussen och CT60-bussen, tar emot avbrott från både
moderkortet och CT60:ns expansionskontakter (där SuperVidel sitter) och
avgör om en IACK-cykel ska gå till SuperVidel eller till moderkortet (MFP).
SV2-drivrutinen gjorde en dummyläsning av `0xFFFF8240` "to satisfy
ABE-chip". Om IACK någon gång hamnar fel kan processorn få fel vektor och
hoppa till fel undantagshanterare, vilket skulle kunna ge "fel stack"-krascher.
Ren spekulation än så länge.
- Kraschen kräver alltså nätverkstrafik, men antal paket vid krasch varierar
  kraftigt (under 1 000 till cirka 48 000). Det talar för en sällsynt
  slumpmässig händelse snarare än ett fast tröskelvärde.

## Åtgärdat hittills

- RX-buffertspill: tidigare accepterades längd upp till 2048 men bufferten
  rymde bara cirka 1596 byte. Nu `SV3ETH_MAX_RX_LEN` = 1518 i både
  kontrollen och `buf_alloc`, och `buf_alloc` görs efter faktisk längd.
- Slot-index från mailboxen maskas nu med `& (PS_DMA_BUFFER_PKTS - 1)` i
  `Check_Rx_Buffers()` och i tömningsloopen i `driver_init()`.
- `ksprintf`/`c_conws` borttagna ur ISR-kedjan. Ersatta med räknarna
  `bad_slot_count`, `oversized_rx_count`, `tx_fifo_full_count`.
- `sv3eth_timeout()` gör inte längre fil-I/O eller `Tgettime`/`Tgetdate`.
  Den anropas från `if_slowtimeout()` i `sys/sockets/inet4/if.c`, som är en
  root-timeout (`addroottimeout`). Där får man inte blockera eller göra
  processbundna GEMDOS-anrop. Returtypen är `void`.
- Läsningen av `0xFFFF8240` i ISR:en borttagen (gjorde ingen skillnad).

## Uteslutet

- De tre diagnosräknarna har varit 0 i alla körningar.
- Buf-läcka vid misslyckad `if_input()`: `if_input()` tar alltid över bufferten,
  även vid fel (se kommentar i `dummyeth.c`). Anropa **inte** `buf_deref()`
  efter `if_input()`.
- Negativa/för stora index: all indexaritmetik är osignerad och maskerad.
- Fil-I/O i timeout-funktionen: kraschar även utan den.
- `mprot040.c` skriver aldrig till TTR-registren, bara läser dem.

## Viktigt om felmeddelandet (sys/arch/sig_mach.c:136-143)

`FATAL("system stack not in proc structure")` utlöses bara när
stackpekaren ligger **ovanför** `curproc->stack + STKSIZE`, alltså helt
utanför processens kärnstack. En överskriden stack (under) ger i stället
`ALERT("stack overflow")`. Kärnstacken är 16 KB + 8 KB (`sys/mint/proc.h`).
Kraschen tyder alltså på att koden kört på en annan stack.

Kandidat: `if_doinput()` i `sys/sockets/inet4/if.c` byter till en delad
statisk stack (`static char stack[8192]`) och kör hela IP/TCP-hanteringen,
inklusive `sv3eth_output`, där. Om något i den kedjan somnar (t.ex.
`c_conws` = `Fwrite(1, ...)` till aktuell process stdout) kan en ny
`if_doinput` starta på samma stack och skriva över den första.

2026-09-29: alla `c_conws` borttagna ur TX-vägen och `sv3eth_timeout`.
De är ersatta med separata räknare, som skrivs ut med
`ifconfig en0 -f /h/root/sv3stat.opt` (filen innehåller raden `stats 1`).
Dessutom är `nif->out_errors` nu ökad vid TX-drop. `sv3log.sh` loggar även
räknarna. Resultat: kraschade ändå och räknarna var 0, så de `c_conws`-
ställena kördes aldrig. **`c_conws`-hypotesen stämmer inte** för den här
kraschen. Själva stack-iakttagelsen ovan gäller fortfarande.

2026-09-30: `in_errors` uppdelad i `rx_buf_alloc_fail` (buffertpoolen tom)
och `rx_if_input_fail` (mottagningskön full). De visas på en tredje
`stats`-rad. Byggd (5 950 byte), föregående version sparad som
`sv3eth22.xix`.

Känd bugg, ej åtgärdad: i `send_packet` frigörs inte TX-slotten om Len
FIFO är full efter kopieringen (`tx_fifo_full_post`), så slotten läcker.

## Om "Operating system killed" (sys/arch/mprot.x:100-165)

- Meddelandet skrivs vid ett minnesskyddsfel (bus error) när den aktuella
  processen är **pid 0** (MiNT själv) eller har `F_OS_SPECIAL`. Felet sker
  alltså i kärnkod utan vanlig aktuell process, t.ex. tomgång, root-timeout
  eller interrupt ovanpå det.
- Kärnan bygger en alert med Type, PC, Addr och BP, men bara om
  `debug_level >= 1` (ALERT_LEVEL). Debug/trace level i bootmenyn stod på 0,
  då skapas ingen alert alls. Ändrad till 1 2026-09-30.
- `_ALERT()` (`sys/debug.c:291`) skriver först till `u:\pipe\alert` för
  XaAES. När GEM körs lyckas det, och sedan stoppar `FATAL()` datorn innan
  XaAES hinner visa alerten. Informationen går förlorad.
- Utan GEM finns ingen `u:\pipe\alert`. Då skrivs
  `MEMORY VIOLATION: type=... AA=... PC=... BP=...` direkt på skärmen.
  Krävs alltså: debugnivå 1 **och** körning utan GEM (FTP-server och
  `sv3log.sh` från textkonsolen).

### Start utan XaAES (för att få se alerten)

- `/sbin/init` på Falcon är Minix/BSD-stil. Den läser `/etc/rc`,
  `/etc/rc.single` och `/etc/ttytab` (`/etc/rc.boot` finns inte). Det finns
  ingen `/etc/inittab`.
- XaAES startas från `/etc/ttytab`, rad
  `console "/c/mint/1-16-1/xaaes/xaloader.prg" tw52 on secure`. Loadern
  laddar ändå modulen från kärnans sysdir (`/c/mint/1-19-cur/xaaes/`), se
  `xaaes/src.km/xaloader/xaloader.c`.
- Konsolläge: kommentera bort xaloader-raden och aktivera
  `console "/usr/sbin/getty console" vt52 on secure`. `INIT=/sbin/init` i
  `mint.cnf` ska vara kvar. Då startar nätverk och FTP via `/etc/rc`.
  Fungerar (2026-10-01).
- `INIT=u:\bin\bash` fungerar dåligt: ingen `TERM` och ingen
  tangentbordstabell.

## Övriga iakttagelser

- ISR:en (`__attribute__((interrupt))`) sparar d0-d1/a0-a2 och fp0-fp1 och
  använder lite stack (kontrollerat med `objdump`). SV2-drivrutinen använder
  i stället ett assembler-omslag (`svethlana_i6.S`) som sparar d0-d7/a0-a6
  och inte rör FPU:n.
- MintNets buffertpool (`sys/sockets/buf.c`) och `addroottimeout` skyddas
  med `splhigh()`/`spl7()` och får anropas från ISR:en.

## Tidigare hypotes (troligen fel, se ovan)

Kärnstacken överskrids. På 68060 finns ingen separat interruptstack, så
interrupt läggs på den aktuella processens kärnstack i proc-strukturen. Vid
tomgång ligger t.ex. Conholio och väntar djupt i kärnan (`Fselect` → `sleep()`),
och ISR-kedjan (`SV3_mbox0_isr` → `sv3eth_service` → `buf_alloc`/`if_input`)
körs ovanpå den redan djupa stacken. Ej bekräftat.

Alternativa spår: VRAM/grafiktrafik i samma DDR som DMA-buffertarna, eller
att grafikdrivrutinens VRAM-allokering kan överlappa `0x9F000000`
(skärmsläckare finns inte, så den kan strykas).

## Nästa steg

1. (Klart) Kraschen löst med `spl7()` i stället för IE-växling, och
   handslaget löser de förlorade slottarna.
2. Committa `sv3eth.c` (handslaget) och `sv3mboxdriver.c` i respektive repo.
3. Hastighet: MOVE16-kopiering, och läckan i `send_packet` vid
   `tx_fifo_full_post`. Väntslingan är klar, se "Hastighet (2026-11)".
4. (Historik) `in_errors` vid uppstart, nu borta efter handslaget: ibland `rx_if_input_fail`, ibland
   `rx_buf_alloc_fail` (62–272 st). **Inte** p.g.a. kvarstående IE: enligt
   VHDL-koden nollställer CT60-reset de fyra IE-bitarna (en per mailbox;
   bara mbox0 används). Mailbox-FIFO:erna i Xilinx-IP:t nollställs däremot
   inte. Trolig orsak: ARM-sidan samlar paket mellan `driver_init()` och
   `ifconfig en0 up`. När IE slås på i `sv3eth_open()` tar ISR:en hela
   backloggen på nivå 6 i ett svep, så att mottagningskön (60) eller
   buffertpoolen tar slut. `IFF_UP|IFF_RUNNING` sätts direkt efter
   `open` (if.c:390). Förslag: töm och kvittera mailboxen i
   `sv3eth_open()` innan IE slås på.
5. Möjliga senare ändringar: ISR med assembler-omslag som i SV2, eller låta
   ISR:en bara kvittera och schemalägga `sv3eth_service` via
   `addroottimeout(0, ..., 1)`.

(Klart: stackstorlek och kontrollen i `sig_mach.c` utredda, ISR-prologen
kontrollerad med `objdump`. `-fstack-usage` behövs inte.)

Senare, när kraschen är löst: TX-kö via `if_enqueue()` när alla TX-slottar är
upptagna. Kräver ny dequeue-logik vid TX-ACK i `Check_Rx_Buffers()`. Den gamla
dequeue-koden i filen är från SV2 och fungerar inte med mailboxen.

## Hastighet (2026-11)

- Mätning: 16 MB slumpfil via FTP med `curl` mot `/ram/` på Falcon, md5 på
  nedladdningen. Ett nytt filnamn per uppladdning, ~5 s mellan sessionerna.
- **TX-väntan (commit `d2367855`):** den gamla slingan (1000 varv med
  `volatile` räknare på stacken + `nop`) tog ~230 µs per paket. Ersatt med en
  asm-slinga (`nop`/`subq`/`bne`) kalibrerad mot `_hz_200` i `driver_init()`
  (bästa av tre mätningar på 20 ms) och `SV3ETH_TX_SETTLE_US` = 15 µs för alla
  paket, eftersom skriv-FIFO:n (128 ord) kan hålla data från andra drivrutiner.
  CT60: 9 loops/µs, 135 varv. Visas på sjätte `stats`-raden.
  Sändning 2,49 → **4,02 MB/s** (+62 %). Mottagning till `/ram/` oförändrad,
  0,8–1,2 MB/s (begränsad av ramfs, se nedan).
- Bryggans FSM (`zt_ct60_bridge_fsm.vhd`): single-beat-skrivning minst tre
  cykler à 200 MHz per ord, MOVE16-skrivning ett ord varannan cykel. Båda
  tömmer FIFO:n fortare än 060 fyller den.
- **Statusbit "skrivvägen tom" är fel lösning:** den är global, så trafik från
  sv3fs skulle fördröja sv3eth. Rätt lösning är ordning per mailboxord: ordet
  släpps till ARM först när de skrivningar som låg före det i FIFO:n har fått
  B-svar (kräver räkning av B-svar, i dag `bready='1'` utan uppföljning).
- **Mottagning:** `rx_buf_alloc_fail` ökade 32 → 73 under tre uppladdningar
  (~33 000 paket). `buf_alloc(..., BUF_ATOMIC)` i ISR:en misslyckas när
  MintNets pool (block på 32 KB, `sys/sockets/buf.c`) är tom. Nytt block läggs
  till först via root-timeout (`addmem`), och `gc` lämnar tillbaka oanvända
  block, så varje skur slår i botten. Varje kastat paket kostar en
  TCP-omsändning (Windows RTO ≥ ~300 ms).
- **Mottryck (2026-11-29):** när `buf_alloc()` misslyckas kvitteras slotten
  inte, utan läggs i `rx_pending[64]` tillsammans med alla senare RX-slottar.
  Root-timeouten `sv3eth_rx_retry()` försöker igen. Mailboxen läses ändå, så
  TX-ACK syns. `sv3eth_close()` kvitterar slottar i kön. Slotten kvitteras
  nu direkt efter kopieringen, före `if_input()`. `rx_buf_alloc_fail` räknar
  nu misslyckade försök, inte förlorade paket. Sjunde `stats`-raden:
  `rx_deferred`, `rx_retry (nomem)`, `rx_pending (max)`.
  - En timeout med delta 0 läggs **först** i kärnans lista (`inserttimeout()`
    i `sys/timeout.c`), före `addmem()`. Därför fyller `sv3eth_rx_retry()`
    själv på poolen med `buf_alloc(..., BUF_NORMAL)` + `buf_deref()` (lägger
    till ett block via `kmalloc`, tillåtet i root-timeout).
  - Resultat: 104 slottar i kön och 6 omkörningar under 4 × 16 MB (~45k
    paket), inga paket kastade (förut 41 per 3 × 16 MB). Hastigheten är
    oförändrad.
  - Vid uppstart kastas några tiotal gamla paket (`rx_if_input_fail` ≈ 44):
    tömningen i `sv3eth_open()` kvitterar 64 slottar, Linux fyller dem direkt
    ur sin kö, och hela backloggen går till `if_input()` på en gång.
    Ofarligt, inget att åtgärda.
- **Flaskhalsen vid mottagning är ramfs, inte nätet:** uppladdning till
  `/dev/null` på Falcon ger **3,36 MB/s**, till tom `/ram/` 1,2 MB/s. ramfs
  blir dessutom långsammare ju mer den fylls (1,20 → 0,89 → 0,68 MB/s för tre
  filer à 16 MB efter varandra, tillbaka till 1,18 när filerna tagits bort).
  Mät nätverkshastighet mot `/dev/null` (`curl -T fil
  'ftp://192.168.10.10/%2Fdev/null'`).
- MiNTNet använder fördröjd TCP-kvittering (`tcpin.c`, `TCP_ACKDELAY`), så
  Falcon skickar få paket under mottagning. Kvitteringen av RX-slottar
  (`(slot<<16)|0xFFFF`) går direkt till `len_fifo` utan väntan.
- Kärnfel i ramfs hittat under mätningarna: `while (table [i] && i < size)`
  läste förbi tabellen när den var exakt full (filer på 2^n × 128 KB, t.ex.
  16 MB), så att `in.ftpd` dödades med "MEMORY VIOLATION, Type: free" när en
  sådan fil skrevs över eller togs bort i `/ram/`. Rättat i commit
  `fe3e3bca` (ej skickat upstream, där felet finns kvar). Ny kärna
  `mint060.prg` på Falcon, förra som `mint060.lst`.

## Loggning

- Skriptet `/c/sv3log.sh` på Falcon loggar `ifconfig en0` var tionde sekund
  till `/c/sv3log.txt` med `sync` efter varje skrivning. Varje session börjar
  med en rubrikrad.
- Falcon har IP `192.168.10.10`. Loggen kan hämtas via FTP, t.ex.
  `curl --netrc 'ftp://192.168.10.10/%2Fc/sv3log.txt' -o sv3log.txt`
  FTP-servern startar i `/h/home/instream`, och sökvägar i en `ftp://`-URL
  räknas därifrån. `%2F` (kodat `/`) först i sökvägen gör den absolut.
  I råa FTP-kommandon (`-Q 'RNFR ...'`) skrivs vanliga `/c/...`.

## Viktiga regler i koden

- Funktioner som får anropas från interrupt (enligt kommentaren i filen):
  `buf_alloc(..., BUF_ATOMIC)`, `buf_deref(..., BUF_ATOMIC)`, `if_enqueue()`,
  `if_dequeue()`, `if_input()`, `eth_remove_hdr()`, `addroottimeout(..., 1)`.
- Inga BIOS/GEMDOS-anrop i ISR-kedjan eller i root-timeouts.
- Ändra en sak i taget mellan testkörningar.

## sv3tty – seriekanaler mellan 060 och Linux (klart 2026-11)

- Virtuella serieportar `ttySV0..15` över mailbox-kanal 1 (`0x80013040`,
  ingen interrupt på 060-sidan, pollas). Rör aldrig IE-bitar eller mbox0
  (sv3eth). Protokollet: `sys/xdd/sv3tty/PROTOCOL.md`. Delad
  protokollkod: `sv3tty_proto.c/.h`. Teckenkonvertering Atari ↔ UTF-8:
  `charset.c/.h`.
- 060-sidan i `sys/xdd/sv3tty/`:
  - `tos/`: TSR `sv3tty.prg` (Timer C-hook, BIOS-enheter via Bconmap,
    HSMODEM/DRVIN-stöd) och spårningsversionen `sv3ttydb.prg`.
  - `mint/`: `sv3tty.xdd`, enheter `u:\dev\ttySV0..15`, root-timeout var
    5 ms. `make` ger `.compile_060/sv3tty.xdd`.
  - `sv3term/`: terminalprogram för MiNT-fönster (rått läge, fönsterstorlek
    via `TIOCSWINSZ`/`SIGWINCH`, UTF-8-konvertering, Ctrl-T avslutar,
    standardport `ttySV1`).
  - `test/`: `sv3ttest.tos`, terminal under ren TOS (översätter ANSI-färger
    till TOS VT52-färger).
- Linux-sidan: `sv3tty.ko`, recept `recipes-modules/sv3tty` i
  PetaLinux-repot. Getty: `ttySV0` med `TERM=st52` (TOS, CoNnect,
  sv3ttest), `ttySV1` med `TERM=vt100` (Conholio, Toswin2).
  `/etc/profile.d/sv3tty.sh` sätter UTF-8-`LANG` och färgprompt (ej st52).
- **Conholio och Toswin2 emulerar VT100/ANSI, inte VT52** (`ESC D` = Index,
  `ESC A/C/Y/K` ignoreras). Färger och invers fungerar, fetstil inte.
- **sysvinit läser bara första posten i varje fil i `/etc/inittab.d`**,
  därför en fil per port (`sv3tty.tab`, `sv3tty1.tab`). `init q` tar in en
  ny fil, men inte nya rader i en befintlig.
- En getty startad för hand fungerar inte: OPEN från 060 ger hangup, och
  init måste starta en ny getty för att prompten ska komma.
- Öppet: HDDRIVER fastnar ibland på IDE BSY (DOM-disken, E:) när CoNnect
  avslutas med TOS-drivrutinen aktiv. Orsak okänd.
- Kosmetiskt: långa kommandon i bash-historiken kan skriva över prompten i
  Conholio (troligen radbrytning i sista kolumnen). Användaren lever med det.

## IKBD-genomkoppling i FPGA:n (påbörjat 2026-11-09)

- Mål: ett expansionskort fångar Falcons IKBD-linjer, så att ARM-sidan
  senare kan injicera tangentbordsdata (USB HID → IKBD) via en UART i FPGA:n.
- Kablage: kortets JP5 (1 = RX, 3 = TX, 5 = TX_ORIG) går med en rak
  Micro-Lock-kabel till SV3 JP2 (1 = TX_ORIG, 3 = TX, 5 = RX), alltså stift
  1 ↔ 5. Uppmätt 2026-11-13: 1↔5, 3↔3, 5↔1, alltså rätt.
  Stift 2 i J18 på moderkortet är ett nyckelstift (ingen pinne, ingen
  ledare), därför är det inte genomkopplat på IKBD-kortet.
- Pinnar (samma på Z-turn V1 och V2, CN2 53/55/57): `f030_ikbd_tx` H16
  (OUT, till Falcon via 74LCX245 som alltid är aktiv), `f030_ikbd_rx` H17
  (IN, oanvänd än), `f030_ikbd_tx_orig` F19 (IN, från tangentbordet).
  Portnamnen är samma som näten i Altium-schemat.
- VHDL: `F:\VHDL\SV_no_cache_rev531\zt_main.tve` (genererar `zt_main.vhd`).
  Två vippor på `axi_clk` (200 MHz, `clk_fpga_0`) under `ps_arm_regs_i`,
  inneslutna av en kommentarsruta, så att TVE lägger dem i en gemensam
  process. `REVISION` höjd till 305.
- XDC i `F:\VHDL\mys-xc7z020-trd\...\constrs_1\new\`: pinnar i
  `sv3_pins.xdc`, `ASYNC_REG` och false path i `clocks.xdc`. Syntes och
  implementering ok, med bara de vanliga timingfelen på `clk_fpga_0` och
  `ct60_clk_dcm`.
- TVE-format: objekt `$TYP ... %TYP`, koordinater från övre vänstra hörnet.
  Signaler kopplar till `objektindex<TAB>stiftindex`, där index räknas över
  block, makron, kommentarer och embedded i filordning. Nya objekt läggs
  före första `$VHDL_signal` så att befintliga index inte ändras.
- Committat i SVN som r727 (2026-11-12). Utan kortet påverkar
  bitströmmen inte tangentbordet.
- Kortet monterat 2026-12-04: hylslist nedåt på undersidan vid JP3 (mot
  J18, nyckel vid stift 2), stiftlist på ovansidan vid JP4 med stift 7
  bortklippt (tangentbordskabelns nyckel). Ledningsprovat.
- **Prov 2026-12-04 med rev 306 (som innehåller genomkopplingen från
  rev 305):** tangentbord, mus och Caps Lock fungerar normalt i FreeMiNT
  (texteditor). Hela vägen tangentbord → F19 → FPGA → H16 → Falcon fungerar.
  Riktningen Falcon → tangentbord (`KEYBD_RX`, rakt genom kortet) är
  **inte** provad: Falcons tangentbord har ingen Caps Lock-lampa, Caps Lock
  sköts helt i TOS. Prov: XBIOS `Ikbdws` med `0x13` (pausa, tangentbord och
  mus ska stanna) och sedan `0x11` (fortsätt).
- **Design (2026-12-05, ej påbörjad i VHDL):**
  - Nytt underschema till `zt_main`, förslagsvis `ikbd_linux_mux`, med allt
    som rör IKBD: UART RX på `tx_orig`, FIFO:er, sammanfogare (injektor och
    arbiter är samma block), UART TX till `f030_ikbd_tx`, senare en
    lyssnande UART RX på `f030_ikbd_rx`. Synkvipporna flyttas dit.
  - Ta emot och skicka vidare (store-and-forward) i stället för
    bitgenomkoppling: 1,28 ms fördröjning, men inga krockar. 7812,5 baud
    8N1, delare 25 600 (1 600 vid 16× översampling) på 200 MHz `axi_clk`.
  - UART RX ger `data[7:0]` + `valid`-puls (+ `frame_err`), FIFO som egen
    instans efter. Tangentbords-FIFO ~16 byte, Linux-FIFO ~32 × 9 bitar.
  - Linux markerar paketslut med bit 8. Ett Linux-paket startas först när
    hela paketet ligger i FIFO:n (räkna paketslut).
  - Tangentbordets paket avgränsas med tabell på första byten: `0x00–0xF5`
    1, `0xF6` 8, `0xF7` 6, `0xF8–0xFB` 3, `0xFC` 7, `0xFD` 3, `0xFE–0xFF` 2.
    Tidsgräns för tystnad inom paket som skydd mot felräkning. Om 6301:an
    skickar paketens bytes direkt efter varandra är okänt.
  - Rådatalägena `0x18`/`0x19` saknar rubrikbyte och kan inte avgränsas.
  - Register i `ps_arm_regs` med prefix `ikbd_`: TX-data 9 bitar +
    skrivpuls, status (lediga platser, antal i lyssnar-FIFO, spillflaggor),
    senare RX-data från lyssnaren.
- **Skapat 2026-12-05 (ej i SVN, ej inkopplat i `zt_main`):** i
  `F:\VHDL\SV_no_cache_rev531\` lövblocken `ikbd_uart_rx`, `ikbd_uart_tx`,
  `ikbd_framer` (längdtabell, paketslut i bit 8, tidsgräns 20 ms,
  `pkt_open`, statistik i µs), `ikbd_merge` och `ikbd_flags` (`.vhd` +
  symbol-`.tve`), samt schemat `ikbd_linux_if.tve` (genererat med skript,
  blocken behöver flyttas om i TVE och `.vhd` genereras där). Alla tre
  FIFO:er är `fifo_fwft_2n_slv` (distribuerat RAM); dess symbol-`.tve` hade
  generics utan `G_` och är rättad. Namnregel: signaler efter linjen
  (`orig_ikbd_tx_*`, `sniff_ikbd_rx_*`, `ikbd_tx_*`), arkets portar mot
  registren `linux_*`, näten i `zt_main` `ps_ikbd_*`. Lyssnaren ger
  `linux_sniff_ikbd_rx_data` + `_valid` (FWFT), nästa byte plockas med
  skrivpuls `linux_sniff_ikbd_rx_rd`. `linux_flags`: 0 orig-FIFO spill,
  1 orig ramfel, 2 tidsgräns, 3 linux-FIFO spill, 4 sniff-FIFO spill,
  5 sniff ramfel.
- Simulerat med xsim (`tb_ikbd_linux_if.vhd` i samma katalog, mot en
  referens-VHDL av schemat): rätt byteföljd, Linux-paket inväntar
  tangentbordets paket, tidsgräns och lyssnare fungerar.
- Schemat är tillsnyggat av användaren i TVE och `ikbd_linux_if.vhd`
  genererad utan varningar (2026-12-05). Arkets generics:
  `G_CLKS_PER_US` (200) och `G_TIMEOUT_US` (20000). UART:erna får
  `G_CLKS_PER_US*128`. Ack-/busy-portar sitter på motsatt sida
  (`read_ack` till höger på FIFO:erna) så att återkopplingar går rakt.
- **Registerkarta i `ps_arm_regs` (2026-12-06, PS-adress 0x44A30000):**
  0x00 testord `B16B00B5` (ingen drivrutin läser det), 0x04 cacheline,
  0x08 `REVISION` (generic `G_REVISION`), 0x40 W TX-byte (bit 8 =
  paketslut), 0x44 R antal i Linux-FIFO:n, 0x48 R sniff (7–0 byte, 8
  giltig, 20–16 antal) / W plocka nästa, 0x4C R flaggor / W ettor
  nollställer (`clr_mask` på `ikbd_flags`), 0x50 R luckstatistik / W
  nollställ (`linux_gap_clr`). `REVISION` 307 i `zt_main.tve`.
  TVE uppdaterar symbolfilen automatiskt när en `.vhd` ändras.
- **I `zt_main.tve` (2026-12-06):** `ikbd_linux_if_i` (171, 203) till
  vänster om `ps_arm_regs_i` (nu 212, 193, 24 × 26), med raka nät
  `ps_ikbd_*`. Synkvipporna och deras kommentar är borttagna
  (`ct60_dout_pll` är nu objekt 84, `ikbd_linux_if_i` objekt 85).
  `ASYNC_REG`-raderna för de gamla vipporna i `clocks.xdc` är borttagna.
- VHDL omgenererad i TVE, och de sex `ikbd_*.vhd` tillagda i
  Vivado-projektet med Tcl (2026-12-06).
- **Simulering (2026-12-06):** `tb_ikbd_linux_if.vhd` kör `ikbd_linux_if`
  tillsammans med `ps_arm_regs` via BRAM-porten (register, byteföljd,
  sniff, flaggor, statistik). `scripts\sim_ikbd.ps1` (fristående xsim,
  ej Vivado-projektet) ger `scripts\out\sim_ikbd\ikbd_linux_if.wdb` +
  `.wcfg`. Alla 21 kontroller godkända. `fcnt` i 0x44/0x48 räknar bara
  orden i FIFO:ns minne, inte ordet som redan ligger på FWFT-utgången:
  ledigt i Linux-FIFO:n = 32 − fcnt, väntande sniff-byte = fcnt + valid.
  Användaren vill behålla det så (`fifo_fwft_2n_slv` ska inte ändras),
  det står i kommentaren i `ps_arm_regs.vhd`. I `ikbd_framer` heter
  paketets byteräknare nu `pkt_bcnt` (förut `remain`).
- **Bygge rev 307 (2026-12-06):** `zt_main_rev307_ikbd.bit`/`.xsa`.
  IKBD-logiken finns med (705 primitiver, ASYNC_REG på de fyra
  synkvipporna, pinnar H16/H17/F19). Sämsta slack genom
  `ikbd_linux_if_i` +0,152 ns (setup) och +0,074 ns (hold), genom
  `ps_arm_regs_i` +0,215 ns. `clk_fpga_0` WNS −0,911 ns (591 ändpunkter),
  sämre än rev 306 (≈ −0,45). De värsta vägarna är som förut från
  bryggornas FSM till PS7 `SAXIHP*`, alltså inte IKBD-logik.
  Nästa steg: USB HID → IKBD på PetaLinux-sidan.
- **Prov av IKBD-logiken i rev 307 (2026-12-10, `rev307_gp100`):**
  tangentbord och mus fungerar genom store-and-forward. Statistiken
  (0x50) gav 1 280 µs längsta lucka inom paket och 1 279 µs kortaste
  mellan paket vid musrörelse: **6301:an skickar paketens bytes direkt
  efter varandra.** Luckräknaren mättar vid 0xFFFF (65,5 ms), så ett
  vanligt tangenttryck ändrar inte statistiken (0xFFFF0000 är rätt).
  Injicering från Linux fungerar: `devmem 0x44A30040 32 0x11E` och
  `0x19E` ger "a" på Falcon. Håller man en tangent på Falcon och
  injicerar, stoppas upprepningen: FreeMiNT (`sys/keyboard.c`
  `set_keyrepeat_timeout()`) stoppar upprepningen vid varje släppkod,
  som med ett riktigt tangentbord. Ibland kommer ett extra tecken av den
  hållna tangenten efter det injicerade, oftare när nedtryckning och
  släpp kommer direkt efter varandra (1,3 ms) än med `sleep 0.1`
  emellan. Troligen en kapplöpning med upprepningens root-timeout i
  FreeMiNT. Användaren godtar det. Flagga 4 (spill i sniff-FIFO:n) är
  satt efter varje start: Falcon skickar IKBD-kommandon vid uppstarten
  och ingen läser sniffen.
  **Sniffen provad 2026-12-12** (läsloop med `devmem` under
  Ctrl-Alt-Del till XaAES): `80 01` (reset), `1B 26 12 12 21 55 16`
  (ställ IKBD-klockan, BCD), `1C` `1C` (läs klockan), `12` (mus av),
  `21 8F FF` (läs IKBD-minne 0x8FFF, troligen en sondering från TOS/CT60,
  okänt vad), `08`. Därefter två gånger `08` `0B 01 01` `10` `07 00`
  (FreeMiNT och XaAES), med `12` emellan. Alla paket är hela. Loopen
  hinner ~27 ms per byte (två `devmem` per varv), så tidsstämplarna
  visar inte linjens takt.
  **Riktningen Falcon → tangentbord provad 2026-12-12** med
  `tools/sv3ikbd/ikbdpaus.tos` (Ikbdws 0x13, väntan, 0x11) under
  FreeMiNT: tangentbord och mus döda under pausen, tangenter tryckta
  under pausen kom fram i Conholio efteråt, och `13`/`11` syns i
  sniffen. **All IKBD-logik i rev 307 är därmed provad i hårdvara.**
- **Timinganalys rev 307 (2026-12-07)**, rapporter i
  `F:\VHDL\mys-xc7z020-trd\scripts\out\rev307_ikbd\` (`paths100_clk_fpga_0.tsv`,
  `paths_to_hp.tsv`, `detail_*.txt`). 591 felande ändpunkter:
  - **`axi_clk180`** (`zt_main.vhd` ~rad 1749) = BUFG med `I => not axi_clk`.
    Inverteraren blir en LUT1 i fabriken före en andra BUFG, så Bridge,
    ps_dma_bridge, sblit, dvi m.fl. (≈5 000 laster, alla `falling_edge`,
    alltså samma flank som `axi_clk`) klockas 2,2–2,9 ns senare än PS7.
    Ut mot `SAXIHP*` återstår ≈1,3 ns (184 fel, även ren vippa med fanout 1).
    In från PS7 hjälper skevheten: `WREADY` → 2 LUT → 17 CE i Bridge-FSM:en
    tar 7,15 ns (PS7-pinne → fabrik ≈2,9 ns route) och klarar sig ändå inte.
    Tas skevheten bort måste PS7-utgångarna också registreras direkt
    (fullt registrerad slice på HP-portarna). `zt_main_internal_ct60clk.vhd`
    har redan `axi_clk180 <= not axi_clk` utan BUFG. BUFG:n kom in i
    SVN r697 (2023-08-08). Loggen nämner den inte. Till och med r680 var
    det `axi_clk180 <= not axi_clk;`.
    **Bygge `rev307_clkinv` (2026-12-07)** med ren `not` igen: Vivados
    syntes lägger själv in en BUFG (samma namn, `axi_clk180_BUFG_inst`)
    efter LUT1:an, så strukturen och skevheten (−2,6 ns mot HP) blev
    desamma. WNS −0,618, 466 fel (rev 307: −0,911, 591), bara placering.
    `set_property CLOCK_BUFFER_TYPE NONE [get_nets axi_clk180]` i
    `clocks.xdc` (bygge `rev307_clknobufg`) hjälpte inte: syntesen lade
    ändå in BUFG:n, och resultatet blev identiskt. Raden är borttagen.
    **Underentitet `clk_inv_nobufg`** (`.vhd` + symbol-`.tve` i
    `SV_no_cache_rev531`, instans `axi_clk180_bufg_i` i `zt_main`, tillagd
    i XPR:en) med `clock_buffer_type "none"` på port och intern signal,
    bygge `rev307_clkinvent`: attributet ignoreras också. Syntesen lägger
    in `clk_o_BUFG_inst` efter LUT1:an (3 915 laster), skevheten mot HP
    är −2,76 ns, och WNS −0,898 med 1 039 fel (bara placering).
    **Löst med Tcl-krok (bygge `rev307_bufghook`, 2026-12-07):**
    `scripts\opt_pre_clk180.tcl` som `STEPS.OPT_DESIGN.TCL.PRE` på
    impl_1 (i XPR:en). Den tar bort BUFG:er som drivs av en inverterande
    LUT1 från `FCLK_CLK_0_BUFG`, och `opt_design` flyttar inverteraren in
    i 4 080 klockpinnar. Allt klockas från FCLK_CLK0-BUFG:n (≈25 000
    laster). Mot HP nu +1,18 ns (skevhet −0,15), PS7 → bryggorna
    +0,27 ns. `clk_fpga_0`: WNS −0,601, 121 fel, alla i
    `axi_interconnect_0` (S00 data-FIFO i paketläge → crossbarens
    `m_target_hot_i` R, 6 nivåer) utom 2 i sblit. Hold +0,055.
    **Utan S00-FIFO (bygge `rev307_nofifo`, 2026-12-08):** `STRATEGY`
    0 (Custom), `ENABLE_ADVANCED_OPTIONS` 1, `S00_HAS_DATA_FIFO` 0
    (med `STRATEGY` 2 går FIFO:n inte att stänga av). **Sämre:** WNS
    −1,233, 946 fel. 635 börjar direkt i PS7 (`MAXIGP0ACLK` → 6 nivåer
    → crossbarens `m_target_hot_i` R, net 4,0 ns): FIFO:n var det enda
    registret efter GP0. Regslice "Auto" (3) registrerar alltså inte
    S00. Säkerhetskopia av BD före ändringen i Claudes scratchpad
    (`design_1.bd.before_nofifo`). `validate_bd_design` faller på ett
    gammalt fel (`clk_wiz_spdif_0/clk_in1` FREQ_HZ mot FCLK_CLK1).
    **S00 regslice 4 ("Outer and Auto"), utan FIFO (bygge
    `rev307_s00rs`, 2026-12-08):** bästa hittills. `clk_fpga_0` WNS
    −0,396, 114 fel, hold +0,051, mot HP +1,83. Kvar: 54 från
    `s00_regslice` genom crossbarens adressavkodning (13 slavar, 6
    nivåer, net 4,0 av 5,0 ns) till `m_target_hot_i` CE, 56 från
    `audio_formatter_0` (MM2S/S2MM), 4 från mailbox C31.
    Säkerhetskopia av BD i nofifo-läget: `design_1.bd.nofifo` i scratchpad.
    Läget `rev307_s00rs` är committat i SVN som r730.
    **GP-sidan på 100 MHz (bygge `rev307_gp100`, 2026-12-08):** FCLK_CLK2
    100 MHz (IO PLL) + `rst_ps7_gp100`. Flyttat dit: PS7 M_AXI_GP0 och
    S_AXI_GP0/GP1, `axi_interconnect_0` (ACLK, S00, M00–M11),
    `axi_mem_intercon`/`_1`, `axi_intc_0`, mailboxarnas S1_AXI,
    `audio_formatter_0` (AXI/AXIS) och spdif (AXI/AXIS). Kvar på FCLK0:
    HP0–3, ACP, M12 + `axi_bram_ctrl_0` (Vivado lägger in
    `m12_couplers/auto_cc`), så `ps_arm_regs`/`ikbd_linux_if`/`zt_main`
    är oförändrade. FCLK1 och ljudklockan (49,152 MHz) orörda.
    `clocks.xdc`: false path `clk_fpga_2` ↔ `ct60_clk_dcm`. Resultat:
    **`clk_fpga_0` WNS +0,003 (värst i sblit alpha-multiplikatorn),
    `clk_fpga_2` +0,363, hold ok, 0↔2 ok.** Kvar bara de kända
    ct60_clk_dout/dcm-vägarna (data_o_p → data_o_s, −0,32) och
    hold på ct60-ingångarna (−0,158). FCLK2 kräver ny FSBL (BOOT.BIN)
    **och** ny device tree (`fclk-enable`), alltså PetaLinux-bygge med
    nya XSA:n. Committat i SVN som r731.
    **PetaLinux med rev307_gp100 (2026-12-08):** `petalinux-config
    --get-hw-description ~/xsa_rev307_gp100 --silentconfig`, och
    `&clkc { fclk-enable = <0x7>; }` i `system-user.dtsi` (förut 0x3 från
    `pcw.dtsi`). `pl.dtsi` får `clkc 17` på intc, audio_formatter,
    mailboxarna och spdif. Obs: `images/linux/system.bit` (som
    `bootgen_no_dtb.bif` tar) kopieras från `EXTRA_FILESLIST` i
    `build/conf/plnxtool.conf`, som pekar på bitfilens **namn** i
    `hw-description`. `plnxtool.conf` genereras bara om när
    `project-spec/configs/config` ändras (hashen i `.statistics`), och
    `copy_files()` hoppar tyst över en fil som saknas. Ny XSA med nytt
    bitfilsnamn utan ändring i `config` ger alltså gammal `system.bit`.
    Därför höjs `CONFIG_SUBSYSTEM_FW_VERSION` vid varje ny XSA. Den här
    gången kopierades bitfilen in för hand och `./pl_package.sh` kördes
    igen. BOOT.BIN md5
    `970c5fcd5e88e53bb800c1b3a41ec5d8`, image.ub
    `f51a7a119c8c53e36deadbff83e63c7a` (`*.rev307_gp100` på Ubuntu,
    tidigare filer som `*.pre_gp100`). BOOT.BIN och image.ub måste bytas
    tillsammans.
    **Prov i hårdvara (2026-12-09):** `devmem 0xF8000190` = `0x00200500`
    (FCLK2 = IO PLL / 5 / 2 = 100 MHz), `devmem 0x44A30000`/`0x44A30008`
    ger `B16B00B5`/rev 307 (GP0-interconnecten och `auto_cc` fungerar).
    Nätverket (ping åt båda håll, 4 200 paket) och sv3term i Conholio
    fungerar. Första FreeMiNT-starten efter strömcyklingen gav
    "Operating system killed" ungefär när skrivbordet skulle visas
    (XaAES, ingen adress). Andra starten gick bra. Orsak okänd, troligen
    inte klockbytet (timing klaras, och mailboxarna korsade redan förut
    till ct60-domänen). Om det upprepas: notera kall start eller reset,
    och prova i konsolläge för att få PC.
    **spdif provat 2026-12-13:** 1 kHz-ton
    (`ffmpeg -f lavfi -i "sine=frequency=1000:duration=5" -ac 2 -ar 48000
    -f alsa hw:0,0`) och en MP3 på 48 kHz spelades rent via spdif ut
    till hemmabioförstärkaren. `aplay`/`mpg123` har tidigare inte
    fungerat, använd ffmpeg. CPU med `-benchmark`, (utime + stime) /
    rtime av en kärna: MP3 48 kHz 3,5 %, syntetisk ton 44,1 → 48 kHz
    2,8 % (mest omsampling). spdif in inte provat.
    **Därmed är hela 100 MHz-ändringen (rev307_gp100) provad i hårdvara.**
    **Firmware 1.32.0 (2026-12-09):** kärnfragment
    `user_2026-12-09-12-00-00.cfg` med `CONFIG_DEBUG_FS=y`, och
    `base-files_%.bbappend` lägger till debugfs i `/etc/fstab`.
    `cat /sys/kernel/debug/clk/clk_summary` fungerar på SV3 (provat
    2026-12-10). image.ub md5 `7bbc2b82277f02b9e1d4a40e39ab18c8`, BOOT.BIN
    oförändrad. Rootfs måste föras över samtidigt (nya moduler).
    Utan debugfs: `devmem 0xF8000170/180/190` (FPGAn_CLK_CTRL).
    Torrkörning av kroken går med `open_run synth_1` (inte syntesens
    dcp, där är IP:erna svarta lådor).
    Förut övervägt: Tcl-krok före `opt_design` som tar bort BUFG:n, eller
    `axi_clk` och `axi_clk180` från samma MMCM (CLKOUT0/CLKOUT1 180°),
    där även PS7:s `SAXIHP*ACLK` och resten på 200 MHz klockas från
    CLKOUT0.
  - **`axi_interconnect_0`** (GP0 → 13 slavar, SAMD): regslice "Auto" (3) på
    alla portar, inte "Outer and Auto" (4), avancerade val av, och S00 har en
    512-djup data-FIFO i paketläge. ≈200 fel därifrån, ≈125 från
    `audio_formatter_0`. Allt på FCLK0 200 MHz.

## MOVE16-läsfel från FPGA-DDR (0x9F-området, 2026-11-20)

- Hittat med `sys/xfs/sv3fs/test/sv3bench.tos` (testprogram för sv3fs,
  ej committat). Skrivning med move.l och MOVE16 är felfri, och läsning
  med move.l är felfri (omläsning med move.l ger 0 fel). Bara **läsning
  med MOVE16 (burst)** ger fel.
- Felbilden: en bit i ett ord i bursten får värdet från **nästa** ord.
  Bara 0→1 i mätningarna, och det sista ordet (+C) blir aldrig fel. Andel
  fel när biten är 0 och nästa ord har 1: bit 3 ≈51 %, bit 5 ≈45 %,
  bit 1 och 2 ≈33 %, bit 0 ≈27 %, bit 6 och 8 ≈17–18 %, bit 4 ≈15 %,
  bit 19, 17, 9 och 7 ≈1–2 %, övriga 0.
- Mönstren 0/F/0/F och F/0/F/0, där alla bitar slår om samtidigt, gav
  **inga** fel. Det tyder på att samtidigt switchande utgångar (SSO) gör
  utgångarna långsammare och döljer felet.
- **Tolkning: hold-fel på 060-sidan.** `addr_data` drivs från `data_o_p`
  (stigande flank, `zturn_bus_interface.vhd` ~rad 1253 och `g_addr_data`).
  Nästa ord i bursten hinner fram till 060 innan den samplat det
  nuvarande.
- Vivado (routed dcp, 2023.1), klocka till pinne från `data_o_p_reg[i]`:
  - Bit 0–9 har registret i IOB (OLOGIC): min 3,79–3,91 ns, max
    9,24–9,36 ns. Det är just de som får flest fel.
  - Bit 10–31 har registret i SLICE: min 4,10–4,57 ns, max 10,47–11,38 ns.
  - Alla pinnar är LVCMOS33, 8 mA, SLOW.
- Constraint i `clocks.xdc` (rad ~154): `set_output_delay -clock
  ct60_clk_dcm 0.000 [get_ports {addr_data[*]}]`. Ett enda värde, alltså
  ingen meningsfull hold-kontroll. Timingrapporten visar 15 hold-fel på
  ingångar (`tt[*]`, `addr_data[*]`, värst −0,158 ns) och ett setup-fel
  på `addr_data[14]` (−0,034 ns).
- Riktiga min/max för `addr_data` relativt `ct60_clk_input` vid
  FPGA-pinnen:
  - `-max = Tsu(060) + Dbuf_max + Dtr_max - Cclk_min`
  - `-min = Dbuf_min + Dtr_min - Th(060) - Cclk_max`

  Här är `Cclk` hur mycket senare BCLK når 060 än `ct60_clk` når FPGA:n,
  och `Dbuf` är fördröjningen genom 74LCX245 på SV3. Tsu/Th tas från
  MC68060UM kap. 12. Med Cclk = 0 går ekvationerna inte ihop, så 060
  måste klocka flera ns senare än FPGA:n.
- Användaren antog i simuleringen att CT60:ns klockchip (CDC937 eller
  liknande) ger samma fasläge vid 060 och vid FPGA:n, och att LCX245 har
  ett fast uppmätt värde. Klockchipet känner inte till fördröjningarna på
  SV3-kortet.
- **Nästa steg:**
  1. Huvudmetod: svep fasen för `data_o_p` (och tristate-registren)
     med fasta `CLKOUT_PHASE`-steg och mät felfrekvensen med sv3bench.
     Gränserna där hold- och setup-fel börjar ger fönstret, och mitten
     av fönstret väljs. BCLK vid 060 går inte att mäta: 060 täcks av en
     kylfläns, SV3 täcker CT60 till höger, och undersidan är oåtkomlig.
     Det som går att mäta är komponenterna framför 060 på CT60 och
     ovansidan av SV3 (klocka nära FPGA:n, databit före och efter
     LCX245). Det ger verklig fördröjning genom 245:an och klocka-till-pinne.
     CT63-schemat (`F:\Backup\Hardware\CT60\CT63_schematics.pdf`, blad 1):
     060CLK, SLTCLK (till expansionskontakten X3, där SV3 sitter),
     ABECLK och SDRAM-klockorna kommer alla från IC3 CY2309SC-1H, en
     nollfördröjningsbuffert (oscillator X8 → REF), utan serieresistorer.
     Utgångarna har samma fas vid IC3:s pinnar (skevhet ≤ ~250 ps), så
     klockorna mäts bäst vid IC3:s pinnar om den syns på ovansidan.
     Skillnaden i ankomsttid beror bara på banlängder. SV3:s klocka går
     dessutom via kontakten, så FPGA:n får sannolikt klockan *senare* än
     060. Då kan klockskevhet ensam inte förklara hold-felet.
     Baskortet (`F:\PCB\Projects\SuperVidel3_CT60_Zturn\`, netlistan
     utläst ur PcbDoc):
     - Klockan går JP0:13 (hitre CT60-kontakten) → R105 (0402, ovansidan,
       VALUE 10 Ω, artikelnr i schemat är ett 4,7 k-nummer, kontrollera)
       → J1:17 (`CT60_CLK_FILTERED`). Inget filter, bara en serieresistor.
     - Ej monterad J7 (hålmonterad, stift 2) sitter på klocknätet före
       R105: en bra mätpunkt.
     - Udda stift på J1/J2 ligger i raden längre från den hitre kanten, så
       J1:17 sitter troligen dolt. TA: JP0:12 → R71 27 Ω → J1:16 (jämn
       rad), ingen transceiver.
     - D3: J2:36 → R5 27 Ω → U12 (LCX245, undersidan) A5/B5 → R69 27 Ω →
       JP1:19. Vid CT60-sidan finns AC-terminering, R239 82 Ω (ej
       monterad) + C88 47 pF mot 1,65 V, på 69 platser.
     - Mätpunkter (2026-11-22): Z-turn-kontakterna J1/J2 och CT60-socklarna
       JP0/JP1 är ytmonterade (JP0/JP1 på undersidan) och går inte att
       använda. Klockan är mätt i J7:2 (hål, ≈89 MHz). Genomgående vior
       (Ø0,5 mm, hål 0,3 mm), koordinater i tum från Altiums origo:
       TA (FPGA-sidan av R71) 2,946/1,252 med GND-via 2,989/1,250;
       D0–D7 (FPGA-sidan av 245:an) på rad y≈2,681, x 3,195–3,510
       (D3 = 3,330), GND-vior 3,311/2,664 och 3,356/2,664. Om D-viorna
       ligger under Z-turn är okänt. Omonterade 0402-pads R258–R268
       (ovansidan) ligger på CT60_1_D20–D31, alltså CT60-sidan.
  2. Välj sedan åtgärd:
     - fasförskjuten MMCM-utgång (fast `CLKOUT1_PHASE`, svep med
       sv3bench) för `data_o_p` och tristate-registren, alla i IOB;
     - eller tillbaka till `data_o_n`;
     - och sätt riktiga min/max-constraints.
  3. Dynamisk fasjustering (PSEN/PSINCDEC) kräver ett kontrollregister i
     SuperVidel-registren.
  4. Fassvepet är förberett (2026-11-22, ej byggt eller committat i SVN).
     Oscilloskopmätningen hoppas över. Ändringar:
     - Nytt block `ct60_phase_pll` (`.vhd` + `.tve`, PLLE2_BASE, VCO = 12×,
       steg 3,75°). Det tar `ct60_clk` och ger `ct60_clk_dout`.
     - `zturn_bus_interface` har fått generic `DATA_OUT_MODE`
       (0 = `data_o_p` som förut, 1 = `data_o_s` på `clk_dout`,
       2 = `data_o_n`) och port `clk_dout`.
     - `zt_main.tve`/`.vhd`: instansen `ct60_dout_pll` (objekt 86) och nätet
       `ct60_clk_dout`.
     - `clocks.xdc`: `create_generated_clock -quiet -name ct60_clk_dout`.
     - Läge 1 kräver en fas större än fördröjningen data_o_p → data_o_s,
       annars kommer datan en hel cykel för sent.
     - Bygge 2026-11-22, läge 1, 67,5°: `ct60_clk` går IBUF → BUFG
       (`ct60_clk_IBUF_BUFG_inst`) → både MMCM (X1Y2) och PLL (X1Y0), så
       ingen dedikerad route behövs. data_o_s hamnar i OLOGIC för alla 32
       bitar. Vägen data_o_p → data_o_s: data 0,85 ns, men OLOGIC-setup
       0,71 ns, osäkerhet 0,25 ns och skevhet 0,19 ns ger setup-slack
       −0,14 ns vid 1,875 ns. Minsta fas i Vivado (10 ns) ≈ 2,02 ns ≈ 73°,
       välj ≥ 78,75–82,5°. Hold +8,0 ns. `addr_data` max-slack +0,09 ns
       vid 67,5° (minskar med större fas).
     - Fyra varianter byggda 2026-11-22, `.bit` + `.xsa` i
       `F:\VHDL\mys-xc7z020-trd\zt_main_rev305_dout_phNNNpN.*` (067p5,
       082p5, 105p0, 127p5). Setup data_o_p → data_o_s (10 ns-analys):
       −0,14 / +0,24 / −0,31 / −0,05 ns. Vid 105° och 127,5° placerar
       Vivado data_o_p långt från IOB (route 1,8–2,2 ns), så marginalen
       äts upp. Vid verkliga 89 MHz blir fasen 0,36 resp. 0,44 ns längre,
       så de bör ändå hålla. Ett sent bitvärde syns i sv3bench som
       "föregående ord". REVISION är 305 i alla.
     - Till SV3: kopiera `.bit` till `images/linux/system.bit` på
       Ubuntu, kör `./pl_package.sh`, lägg `BOOT.BIN` på
       `/run/media/BOOT-mmcblk0p1/`, `shutdown -h now` och strömcykla.
       Ingen full PetaLinux-build behövs (PS-konfigurationen är oförändrad).
       På Ubuntu gör `/tmp/pack_bootbin.sh <tag>` detta (bit i `~/`).
       Original: `images/linux/BOOT.BIN.rev305_ikbd_pins`.
     - **Resultat 82,5° (2026-11-22):** sv3bench `-v -n` gav **0 fel i alla
       åtta pass**, även MOVE16-läsning av slumpdata (2 MB per pass).
       Logg: `sys/xfs/sv3fs/test/results/sv3b_ph082p5.txt`. sv3bench har nu
       en sammanfattning i slutet. Loggar läggs i `/h/root/` (på `/c/`
       gäller 8+3) och hämtas med
       `curl --netrc 'ftp://192.168.10.10/%2Fh/root/<fil>'`.
       Nästa: prova 105° och 127,5° (och ev. 67,5°) för att hitta
       fönstrets kanter och välja mitten.
     - **Resultat 67,5° (2026-11-23):** också 0 fel i alla pass
       (`results/sv3b_ph067p5.txt`). Misstänkt bra: kontrollkörning med
       `BOOT.BIN.rev305_ikbd_pins` och nya sv3bench behövs, för att se att
       programmet fortfarande hittar felen och att bytet av BOOT.BIN
       verkligen byter bitström (REVISION är 305 i alla).
     - **Kontroll rev 305 (2026-11-23):** md5 för BOOT.BIN på SV3 stämde i
       alla tre fallen. Med `BOOT.BIN.rev305_ikbd_pins` och samma sv3bench:
       ≈183 000 fel (35 %) i vart och ett av de fyra MOVE16-passen med
       slumpdata, bara 0→1, +C aldrig fel, omläsning med move.l felfri,
       0/F-mönstren OK. Andel per bit: 3 ≈47 %, 5 ≈42 %, 1 ≈29 %, 2 ≈27 %,
       0 ≈23 %, 6 ≈14 %, 4 och 8 ≈13 %, 19 ≈1,2 %, 17 ≈0,8 %, 9/7 ≈0,3 %.
       Logg `results/sv3b_rev305ikbd.txt`. **Fasklockan löser alltså felet,
       och redan 67,5° räcker.**
     - **Resultat 105° (2026-11-23):** 0 fel i alla pass
       (`results/sv3b_ph105p0.txt`), trots −0,31 ns i Vivado för
       data_o_p → data_o_s. Felfritt fönster hittills 67,5–105°.
     - **Resultat 127,5° (2026-11-23):** 0 fel i alla pass
       (`results/sv3b_ph127p5.txt`), trots `addr_data` max-slack −1,57 ns
       i Vivado. Felfritt fönster är minst 67,5–127,5°. Ingen av de byggda
       faserna har nått någon kant av fönstret.
     - Byggda 2026-11-23 för den övre kanten: 157,5° och 187,5°
       (`ph157p5`, `ph187p5`). Setup data_o_p → data_o_s +0,29 / +0,54 ns.
       `addr_data` max −2,41 / −3,24 ns.
     - **Resultat 157,5° (2026-11-23):** 0 fel i alla pass
       (`results/sv3b_ph157p5.txt`). Felfritt fönster minst 67,5–157,5°.
     - **Resultat 187,5° (2026-11-23):** 0 fel i alla pass
       (`results/sv3b_ph187p5.txt`), trots `addr_data` max −3,24 ns i
       Vivado. FreeMiNT startar normalt. Felfritt fönster minst
       67,5–187,5° (≥ 3,7 ns vid 89 MHz). Vivados `addr_data`-constraint
       (0.000, 10 ns) säger alltså inget om den verkliga marginalen.
     - **Orsak i VHDL (2026-11-24):** `CT60_cache_full_assoc` lägger varje
       ord två cykler på `ct60_data_o` (S_PreackN + S_AckN), med ACK i den
       **andra** cykeln. ACK och data går kombinatoriskt via
       `zt_ct60_bridge` till `zturn_bus_interface`. Där registreras
       `ta_p` och `data_o_p` på samma flank, `ta_n_o` går ut på fallande
       flank, och 060 samplar på nästa stigande flank. Det är exakt den
       flank där `data_o_p` (laddas varje cykel utan villkor) tar nästa
       ord. Hold-marginalen är alltså noll cykler och vilar bara på
       utfördröjningen. Med `data_o_n` (före r669) fanns en halv cykel.
       Setup-marginalen är däremot nästan två cykler, så fassvepet hittar
       ingen övre kant inom 0–360°. Felområdet ligger bara nära 0°.
       Alternativ rättning utan fasklocka: ladda `data_o_p` bara när
       `ta_p = '1'` (håll ordet en cykel efter TA), eller ACK i
       Preack-cykeln. Ej gjort. Användaren behåller fasklockan.
     - **Simulering (2026-11-24)** bekräftar förloppet. `tb_zt_main.vhd`
       (sim_1) har `PS_DMA_test` aktiverat och IKBD-portarna tillagda (ej
       committat i SVN). Körd med PHASE 187,5°. Vågform:
       `F:\VHDL\mys-xc7z020-trd\tb_burst_read.wdb` + `tb_burst_read.wcfg`,
       intressant område 115,59–115,68 µs. Spårning i
       `sys/xfs/sv3fs/test/results/sim_burst_ph187p5_trace.txt`. Köra:
       `launch_simulation -scripts_only`, sedan xvlog/xvhdl/xelab/xsim
       från `.sim/sim_1/behav/xsim` (sökvägar till Tcl med `/`).
       Testbänken antar samma klocka vid 060 och FPGA, så den kan aldrig
       visa hold-felet.
     - **Vald fas: 82,5° (2026-11-24).** Hold-kanten ligger nära 0°
       (rev 305 gav ≈47 % fel på bit 3), så 82,5° ger ≈2,6 ns hold vid
       89 MHz. Setup-kanten ligger långt över 187,5°. En liten fas ger
       mest tid för ringningar och för andra läsvägar (register, 0xA0).
       Den bortre kanten behöver inte letas upp.
     - **Rev 306 (2026-11-24):** `PHASE` 82,5 och `REVISION` 306 i
       `zt_main.tve`/`.vhd`. Bit `zt_main_rev306_dout_ph082p5.bit`/`.xsa`,
       BOOT.BIN md5 `46f74e2227776350ded9f7c57d60617f`
       (`BOOT.BIN.rev306_dout_ph082p5` på Ubuntu). Ny placering gav
       data_o_p → data_o_s −0,099 ns (bit 24) i 10 ns-analysen, ca
       +0,19 ns vid 89 MHz. sv3bench: **0 fel i alla pass**
       (`results/sv3b_r306_ph082p5.txt`). Styrningen av 245:orna
       (`bus_data_dir`, `bustr_en_data`, `ta_n`) och deras constraints är
       oförändrade. Committat i SVN som r728 (2026-11-25).
- Användaren vill **inte** ändra constraints för `ta_n`, `bus_data_dir`
  och `bustr_en_data`. TA går troligen inte via någon transceiver, och
  databussen går via 74LCX245.
- sv3fs kan läsa med move.l (~17 MB/s, felfritt) tills felet är rättat.
- 0xA0-bryggan (VRAM) är samma block och har troligen samma fel vid
  MOVE16-läsning.

### SVN-historik för `data_o_n` → `data_o_p`

- r642–r667 (okt 2021–feb 2022): data ut via `data_o_n` (fallande flank,
  IOB). Klockan går direkt från pinnen.
- **r668** (2022-02-13, `clocks.xdc`): klockan går nu via MMCM
  (`ct60_clk_input` → `ct60_clk_dcm`). `-clock_fall`-varianterna för
  `addr_data` är bortkommenterade, och bara `0.000` är kvar.
- **r669** (2022-02-20, "Added ct60_clk DCM... Other fixes too"): byte
  till `data_o_p`. `wait_read_ack_p` blir en vektor med 32 bitar.
  Loggmeddelandet anger ingen orsak. Troligen var orsaken setup-fel i
  timingrapporten efter MMCM-bytet, inte uppmätta datafel.
- r689 (jul 2023): TA flyttas till fallande flank. r690 och r691:
  `bus_data_dir` och `bustr_en_data` flyttas till fallande flank, med
  constraints `-clock_fall -1.5`.
- r701 (aug 2023): 0x9F-bryggan (PS DMA) läggs till, alltså efter bytet.
  MOVE16-läsning därifrån har troligen aldrig testats förut.
- SVN nås med `SVN_SSH` satt till TortoisePlink `-batch` (se minnet).
