# ArcticC OS

ArcticC OS je samostojen operacijski sistem za x86. Projekt vsebuje namizje, vgrajene aplikacije in grafične elemente. Jedro, gonilniki, prevajalnik in IDE se razvijajo v [repozitoriju ArcticC](https://github.com/zannx/ArcticC).

## Gradnja

Podmodul `toolchain/ArcticC` določa točno revizijo prevajalnika, jedra in gonilnikov. Za gradnjo potrebujete Git, PowerShell 7, .NET SDK 10 ter GCC in GNU binutils s podporo za 32-bitni x86.

Prenesite repozitorij z GitHuba in zaženite gradnjo v PowerShellu:

```powershell
git clone --recurse-submodules https://github.com/zannx/ArcticC-OS.git
Set-Location ArcticC-OS
./build.ps1
```

Uporabite `./build.ps1 -Gcc C:\msys64\mingw32\bin\gcc.exe`, če GCC za x86 v Windows ni na `PATH`. Na Ubuntu 24.04 namestite paketa `gcc-multilib` in `binutils`.

Gradnja ustvari sliko Multiboot `build/ArcticC-OS.bin` za zagonski nalagalnik, kot je Limine, in njeno kontrolno vsoto `build/ArcticC-OS.bin.sha256`. Potek **Build ArcticC OS** v GitHub Actions obe datoteki shrani v artefakt `ArcticC-OS`.

Izvorna koda sistema in grafični elementi so v mapah `src` in `ui`. `os-tests.json` opisuje scenarije za referenčni emulator z začasnim diskom ArcticFS.

Zagon razvojne slike z navideznega SATA diska je bil preverjen v QEMU s SeaBIOS in 32 MiB RAM-a. Zaznava notranjega diska AHCI in branje prvega sektorja sta bila preverjena tudi na fizičnem računalniku. Preizkus namestitve in zagona z notranjega diska prek UEFI je še odprt.

## Licenca

Izvorna koda je na voljo pod [licenco MIT](LICENSE).
