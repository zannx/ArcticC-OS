# ArcticC OS

ArcticC OS je samostojen operacijski sistem za x86. Projekt vsebuje namizje, vgrajene aplikacije in grafične elemente. Jedro, gonilniki, prevajalnik in IDE se razvijajo v [repozitoriju ArcticC](https://github.com/zannx/ArcticC).

## Gradnja

Za gradnjo potrebujete združljiv prevajalnik ArcticC z gonilniki za trenutno razvojno različico sistema ter GCC za 32-bitni x86. Trenutna razvojna slika je odvisna od lokalnih sprememb v prevajalniku. Ko bodo objavljene, bo tu navedena preverjena revizija prevajalnika.

Iz korena tega repozitorija z združljivim prevajalnikom na `PATH` zaženite:

```powershell
New-Item -ItemType Directory -Force build | Out-Null
arcticc image . --format bin --hardware-preview --keyboard sl --gcc C:\orodja\gcc.exe -o build\ArcticC-OS.bin
```

Ukaz zgradi sliko Multiboot za zagonski nalagalnik, kot je Limine. Izvorna koda sistema in grafični elementi so v mapah `src` in `ui`. `os-tests.json` opisuje scenarije za referenčni emulator z začasnim diskom ArcticFS.

Zagon razvojne slike z navideznega SATA diska je bil preverjen v QEMU s SeaBIOS in 32 MiB RAM-a. Zaznava notranjega diska AHCI in branje prvega sektorja sta bila preverjena tudi na fizičnem računalniku. Preizkus namestitve in zagona z notranjega diska prek UEFI je še odprt.

## Licenca

Izvorna koda je na voljo pod [licenco MIT](LICENSE).
