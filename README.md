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

Gradnja ustvari sliko Multiboot `build/ArcticC-OS.bin` za zagonski nalagalnik, kot je Limine, ter datoteki SHA-256 in `ArcticC-OS.update`. Potek **Build ArcticC OS** v GitHub Actions shrani vse tri datoteke v artefakt `ArcticC-OS`.

Izvorna koda sistema in grafični elementi so v mapah `src` in `ui`. `os-tests.json` opisuje scenarije za referenčni emulator z začasnim diskom ArcticFS.

Zagon razvojne slike z navideznega SATA diska je bil preverjen v QEMU s SeaBIOS in 32 MiB RAM-a. Zaznava notranjega diska AHCI in branje prvega sektorja sta bila preverjena tudi na fizičnem računalniku.

## Razvojni preizkus namestitve UEFI

`scripts/ArcticC-UefiVirtualInstall.c` je preizkusni namestitveni program za posebej označen navidezni SATA disk v QEMU. Isto sliko navideznega USB-ja lahko uporabite za diske z 512-bajtnimi logičnimi sektorji in vsaj 64 MiB kapacitete. Program prebere kapaciteto izbranega diska in postavi rezervno tabelo GPT na njegov konec. Particijo EFI zapiše na začetek diska, preostali prostor pa pusti nedodeljen.

V QEMU z OVMF in 128 MiB RAM-a je bil zapis na prvotni 64-MiB disk enak referenčni sliki. Po odklopu navideznega USB-ja se je ArcticC OS v0.1.2 zagnal z diska in izvedel proces `pozdrav`. Pri 32 MiB RAM-a OVMF ni zagnal namestitvenega programa. Pri 64 MiB RAM-a je namestitev uspela, Limine pa se je ustavil zaradi pomnilnika. Preizkus uporablja izključno datoteke navideznih diskov.

Za preizkus uporabite 64-bitni MinGW GCC, Python 3.11 ali novejši, QEMU x86-64 in OVMF x64. `BOOTX64.EFI` v spodnjem primeru je zagonski nalagalnik Limine x64.

```powershell
gcc -std=c11 -Os -Wall -Wextra -Werror -ffreestanding -fshort-wchar -fno-stack-protector -fno-asynchronous-unwind-tables -mno-red-zone -nostdlib '-Wl,--subsystem,10,--entry,efiMain,--image-base,0x100000,--dynamicbase,--enable-reloc-section,--no-insert-timestamp' -o build/INSTALL.EFI scripts/ArcticC-UefiVirtualInstall.c
python scripts/Build-ArcticC-UefiVirtualMedia.py --kernel build/ArcticC-OS.bin --loader BOOTX64.EFI --installer build/INSTALL.EFI --output build/uefi-media
python scripts/Test-ArcticC-UefiInstall.py --qemu (Get-Command qemu-system-x86_64.exe).Source --usb build/uefi-media/installer-usb.raw --expected-disk build/uefi-media/expected-sata.raw --ovmf-code OVMF_CODE.fd --ovmf-vars OVMF_VARS.fd --output build/uefi-test --ram-mib 128
```

Za preizkus druge kapacitete pripravite isti USB z dodatkom `--export-payload`. Preizkusu podajte `--expected-payload build/uefi-media/expected-install.img` in `--target-bytes` z želeno kapaciteto v bajtih. `qemu-img` pripravi datoteko QCOW2 in s tem prihrani prostor na gostitelju. Preizkus najprej preveri zavrnitev neoznačenega diska, nato v istem QEMU izvede namestitev in zagon brez USB-ja. Z isto namestitveno sliko je ta postopek uspel na navideznih diskih velikosti 256.000.000.000 in 1.000.204.886.016 bajtov.

## Namestitveni USB

Različica namestitvenega programa, zgrajena z `-DARCTICC_PHYSICAL_INSTALLER`, se privzeto odpre v pregledu samo za branje. Prikaže zaznane notranje SATA diske z modelom, serijsko številko, kapaciteto in predvideno razporeditvijo. Za začetek namestitve uporabnik pritisne `N`, vpiše številko diska in nato vnese izpisano potrditev v obliki `IZBRISI 1`. Prazen ali napačen vnos in `Esc` prekličejo namestitev brez zapisov.

Namestitev zamenja tabelo particij na potrjenem disku in namesti ArcticC OS na novo particijo EFI. Preostali prostor ostane nedodeljen. Pred zapisom program ponovno preveri identiteto izbranega diska. Po zapisu prebere podatke in jih primerja z namestitveno sliko.

Za preizkus istega zagonskega menija uporabite `--installer-menu --export-payload` pri gradnji slike in `--interactive --expected-payload` pri zagonu preizkusa. `scripts/Publish-ArcticC-InstallerUsb.ps1` kopira preizkušeni namestitveni program in paket na obstoječi USB FAT32 ter nastavi pregled kot privzeto možnost v Limine. Skripta pred spremembo menija shrani kopijo obstoječe konfiguracije.

## Posodobitve

Po vzpostavitvi omrežne povezave v Terminalu uporabite `update check` za primerjavo nameščene različice z [izdajo na GitHubu](https://github.com/zannx/ArcticC-OS/releases/latest). Ukaz `update download` prenese sliko in preveri njeno velikost ter SHA-256. `update status` pokaže stanje, `update discard` pa sprosti zasedeni pomnilnik.

Na združljivem navideznem disku A/B ukaz `update download` preveri novejšo izdajo in jo trajno pripravi za režo B. Po ponovnem zagonu zagonski program preveri zapis in zažene poskusno različico. Če različica potrdi zagon, ostane privzeta. Če potrditev manjka, se vrne na delujočo režo A. Kadar je B aktivna ali že čaka na poskusni zagon, je zaščitena pred prepisovanjem. `update discard` sprosti samo RAM.

Zapis za režo B je vključen v razvojno gradnjo `Build-ArcticC-UefiWatchdogKernel.ps1 -Healthy`. Na voljo je v namenskem preizkusu QEMU in pri namestitvi z omogočenim watchdogom. Običajna gradnja preneseno sliko hrani v RAM-u do ponovnega zagona.

## Preizkus samodejne vrnitve na prejšnjo različico

`scripts/ArcticC-UefiAb.c` je zagonski program za namestitev A/B in preizkus v QEMU. Ohrani delujoči sistem v reži A, ločeno zapiše sliko B in jo preveri s ponovnim branjem. Pred poskusom zagona B trajno zabeleži, da je bil poskus porabljen. Če manjka veljavna potrditev ali se poskus konča s ponovnim zagonom zaradi watchdog-a, izbere režo A. Prekinjen zapis ali neveljavno stanje prav tako vodita v režo A.

`scripts/ArcticC-UefiAbFailure.c` je namerno neuspešen zagonski program. Preveri, da lahko prebere sliko B, vklopi časovnik UEFI in obstane pred zagonom jedra. `scripts/Test-ArcticC-UefiAb.py` v enem izoliranem QEMU s 128 MiB RAM-a preveri trajni zapis B, samodejni ponovni zagon, nespremenjeno različico A in izvedbo procesa `pozdrav`. Uporabi samo navidezni disk s poskusno oznako.

Oba programa EFI zgradite z enakimi zastavicami MinGW kot namestitveni program zgoraj. Preizkusu podajte `--manager` za prvi program, `--failure` za drugi program, `--loader` za Limine x64, `--active` in `--candidate` za dve različni sliki sistema, `--active-version` za pričakovano različico A ter poti do `--qemu`, `--ovmf-code`, `--ovmf-vars` in nove izhodne mape `--output`.

Za preizkus po zagonu jedra zgradite še `scripts/ArcticC-UefiAbWatchdog.c` kot program EFI ter ga podajte z `--failure`. Možnost `--hardware-watchdog` doda emulirani krmilnik i6300esb. Jedro z namernim zastojem in jedro s potrditvijo sestavite s `scripts/Build-ArcticC-UefiWatchdogKernel.ps1`, drugo z možnostjo `-Healthy`. Zdravo jedro po prikazu namizja zapiše potrditev na namenski sektor navideznega diska in izklopi watchdog. Če preizkusu podate `--healthy-candidate` in `--healthy-version`, v istem QEMU preveri še, da uspešno potrjena slika ostane privzeta po naslednjih zagonih.

Možnost `--release-tls` zažene tudi prenos izdaje prek lokalnega HTTPS strežnika, ki uporablja poti in preusmeritev GitHub Releases. Preizkus začne s prazno režo B in primerja zapis na navideznem disku s preneseno sliko. Za pripravo testnega potrdila v okolju s paketom `cryptography` zaženite `python scripts/arcticc_uefi_release_fixture.py build/release-tls`. Sliki A podajte `-Healthy -Version 0.1.1 -ReleaseFixtureTrust build/release-tls/trust.h`, sliko B pa zgradite z `-Healthy` in jo podajte preizkusu z `--candidate`. Dodajte `--release-tls build/release-tls --hardware-watchdog --active-version 0.1.1 --healthy-version 0.1.2`.

Za gradnjo testne izdaje A/B za GitHub Releases uporabite `./build.ps1 -AbTestRelease`. Gradnja uporabi različico iz datoteke `VERSION` in pripravi sliko, manifest ter SHA-256. Testno izdajo objavite kot predizdajo. Za neposredni preizkus prenosa zgradite starejšo sliko A z `-Healthy -Version 0.1.2 -GitHubTestReleaseVersion 0.1.3` in preizkusu podajte `--github-release --hardware-watchdog --active-version 0.1.2 --healthy-version 0.1.3`. Kot `--candidate` podajte binarno datoteko javne predizdaje za primerjavo po prenosu. Poskusni stroj lahko vzpostavi TLS samo do GitHuba in njegovega strežnika za datoteke izdaj. Preverjanje potrdil TLS uporablja javne korenske certifikate v ArcticC OS.

## Namestitev z watchdogom na notranji disk

Nova namestitev A/B uporablja notranji SATA disk s 512-bajtnimi sektorji. Namestitveni program odpre pregled samo za branje. Po izbiri diska in vnosu potrditve ustvari GPT glede na kapaciteto diska, zapiše sistem A in pripravi ločeni območji za stanje zagona ter prenos slike B. Začetni sistem A na tem disku služi za obnovitev.

Pripravite običajni `-Healthy` kernel in prevedite `ArcticC-UefiVirtualInstall.c` z `-DARCTICC_PHYSICAL_INSTALLER -DARCTICC_PROJECT_INSTALL -DARCTICC_AB_INSTALL`. Kot upravitelja uporabite `ArcticC-UefiAb.c`. `ArcticC-UefiAbWatchdog.c` prevedite z `-DARCTICC_INSTALLED_AB -DARCTICC_AB_SLOT_A` za A in z `-DARCTICC_INSTALLED_AB` za B. Paketu `Build-ArcticC-UefiVirtualMedia.py` podajte `--installer-menu` ter ustrezne datoteke za `--ab-manager`, `--ab-watchdog-a` in `--ab-watchdog-b`.

Jedro osvežuje watchdog ob napredku namizja. Po uspešnem zagonu B z ukazom `shutdown /r /t 0` zabeležite urejen ponovni zagon. Ob zamrznitvi ali prekinitvi napajanja po zagonu B nadzornik izbere A. Ta vrnitev temelji tudi na zapisu na disku, ker lahko firmware pobriše podatek o vzroku zadnjega restarta. Fizična podpora je omejena na Intel Lynx Point-LP `8086:9c43`, kadar firmware omogoča watchdog. Na drugem podprtem namestitvenem disku se brez razpoložljivega watchdog-a zažene A.

Za preizkus zgradite delujoče jedro A in ločeno jedro B z `-Healthy -HangAfterDesktopSeconds 24`. Namestilnik EFI za ta preizkus prevedite še z `-DARCTICC_AB_TRIAL_INSTALL`. Paketu podajte jedro A prek `--kernel` in jedro B prek `--ab-trial`.

Skripti `Test-ArcticC-UefiAb.py` podajte nastalo sliko USB prek `--installed-usb` ter dodajte `--bundled-trial`, `--active` za jedro A, `--candidate` za jedro B in njuni različici prek `--active-version` in `--healthy-version`. Skripta v enem izoliranem QEMU z emuliranim watchdogom i6300esb preveri pregled, namestitev, odklop navideznega USB-ja, namerno zamrznitev B in vrnitev v A.

### Fizični preizkus na ASUS-u

**Uspešno, 6. decembra 2026.** Po poročilu uporabnika je na računalniku ASUS z notranjim diskom SATA `ST1000LM024 HN-M101MBB` (1 TB) testna različica B (`0.1.5`) namerno zamrznila. Računalnik se je samodejno ponovno zagnal z notranjega diska brez priklopljenega USB-ja. Ukaz `update status` je izpisal `0.1.4`, različico v reži A.

SHA-256 testne slike B je `b835ed24459ff5ec5129821271397ebabe9e1d0fdaf1286798df386450540040`.

## Projektne datoteke na notranjem disku

Gradnja `-AbTestRelease` omogoči namensko 128-MiB particijo FAT32 z dolgimi imeni in podmapami, vključno z `.git`. Gonilnik pred dostopom preveri oznako namestitve, serijsko številko diska in obe kopiji GPT. V Terminalu `project stat` pokaže stanje, `project ls` izpiše vsebino, `project mkdir` ustvari mapo, `project write` shrani besedilo in `project read` odpre datoteko.

Za novo fizično namestitev s projektno particijo sestavite `INSTALL.EFI` z `-DARCTICC_PHYSICAL_INSTALLER -DARCTICC_PROJECT_INSTALL`. Particija se ustvari samo na ustreznem SATA disku, izbranem in potrjenem v namestitvenem programu. Obstoječe namestitve za ta prostor potrebujejo ločeno pripravo particije.

Za preizkus ustvarite zagonsko sliko z `scripts/Build-ArcticC-UefiVirtualMedia.py --project-disk --kernel … --loader … --output …`. `scripts/Test-ArcticC-ProjectDisk.py` uporabi datoteko `arcticc-project.raw` kot notranji SATA disk v enem izoliranem QEMU. Preveri zapis, ponovni zagon, obstoj datotek in zgoščeno vrednost vseh podatkov zunaj projektne particije.

## Samodejna objava različice

GitHub Actions ob spremembah preveri gradnjo, zapis posodobitve v režo B, uspešen poskusni zagon in obstoj projektnih datotek po ponovnem zagonu. Ko na `main` pride višja različica iz datoteke `VERSION`, uspešni preizkusi dovolijo oznako preizkušenega commita in objavo datotek. Izdaja postane `latest` po preverjanju SHA-256 vseh naloženih datotek. Objavni korak uporabi vgrajeni `GITHUB_TOKEN` z dovoljenjem za objavo izdaje.

## Licenca

Izvorna koda ArcticC OS je na voljo pod [GNU GPL, različica 2 (GPL-2.0-only)](LICENSE). Izvajalne knjižnice in javni SDK, ki so izrecno označeni z MIT, omogočajo razvoj aplikacij pod licenco po izbiri njihovega avtorja. Neodvisni programi, ki uporabljajo javni sistemski vmesnik, zaradi tega sami po sebi ne postanejo predmet GPL.

Izjeme, licence tretjih oseb in obseg licence so navedeni v [LICENSES/README.md](LICENSES/README.md). Podmodul `toolchain/ArcticC` ima lastne licenčne pogoje. Prejšnje izdaje ohranijo licence, pod katerimi so bile izdane.

Nove binarne izdaje vsebujejo tudi arhiv ustrezne izvorne kode `ArcticC-OS.source.zip` z natančno revizijo sistema, pripetega podmodula in gradbenimi skriptami. Za gradnjo iz Git repozitorija uporabite ustrezni označeni commit in `git submodule update --init --recursive`. Kadar binarno sliko distribuirate zunaj GitHub Releases, lahko arhiv natančne potrjene revizije izdelate z `python scripts/Archive-ArcticC-Source.py build/ArcticC-OS.source.zip`.
