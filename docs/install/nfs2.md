# Need for Speed II SE

| | |
|---|---|
| Edition tested | Need for Speed II Special Edition (Electronic Arts, 1997; English and Spanish) |
| Volume label | `NFSIISE` |
| Disc layout | Data only (`.iso` is fine) |
| Disc needed to play | Yes. Tracks, music and movies stay on the disc. |
| Installer | InstallShield 3 (EA setup); plain files |
| Install folder | `D:\NFS2SE` (about 91 MB) |
| w98 status | playable |
| No-Windows install | Verified: the result boots in w98 and reaches gameplay |

## Install on a Mac without Windows

```sh
tools/install/install nfs2 game.iso -o ~/w98/nfs2
```

The recipe copies the files of a Maximum install and derives `install.win` from the disc's `INSTALL.NFS`, pointing the remaining folders at `E:`.

The exact steps are in `tools/install/games/nfs2.recipe`.

Then play it directly or build a package:

```sh
build/w98 nfs2 --data ~/w98/nfs2 --iso game.iso
tools/pack nfs2 --from ~/w98/nfs2/D/NFS2SE --disc game.iso
```

## Install with the original setup

Only needed if the recipe does not fit your edition. See [Using Windows or Wine](README.md#using-windows-or-wine).

1. Run `E:\AUTORUN.EXE` and choose English.
2. Click Install and accept the license.
3. Set the destination to `D:\NFS2SE`.
4. Choose Maximum.
5. If setup offers the 3Dfx version, install it. Without a 3Dfx card in the VM, copy `NFS2SEA.EXE` from the disc root into the folder afterwards.
6. Decline DirectX 5.

## Registry and C:\WINDOWS files

Setup writes these values. The game finds its data through `install.win`.

```reg
REGEDIT4

[HKEY_LOCAL_MACHINE\Software\Electronic Arts\Need For Speed II SE]
"DisplayName"="Need For Speed II SE"

[HKEY_LOCAL_MACHINE\Software\Electronic Arts\Need For Speed II SE\1.0]
"DisplayName"="Need For Speed II SE"
"Language"=dword:00000001
"Components"=dword:00000001
```

## Runtime DLLs and codecs

None.

## Known quirks

- w98 runs the Glide executable `nfs2sea.exe`. With `--soft` it runs the software renderer `nfs2sen.exe`.
