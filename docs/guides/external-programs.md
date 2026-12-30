# LibreOffice and ffmpeg

Use the LibreOffice and ffmpeg that you installed yourself.

> **Status:** in development. The code is written, but was not compiled or tested yet and is not published.

Vcol can work with a LibreOffice or an ffmpeg that you have installed. **Only if you want that, and only after you have linked it yourself.**

## What Vcol does not come with

Neither program is part of Vcol. Vcol does not contain, download or recommend them, and does not look for them by itself. Everything else works without them.

## Linking

```bash
vcol external                                    # which ones are there, and which may be used
vcol external link libreoffice
vcol external link ffmpeg /opt/ffmpeg/bin/ffmpeg
vcol external unlink ffmpeg
```

The exact commands are in the [reference](../reference/cli/convert.md#vcol-external). The link is kept in your account and never goes along with a file.

## Documents

With LibreOffice, texts, sheets and slides can be turned into PDF and other formats: [`vcol office`](../reference/cli/convert.md#vcol-office).

## Sound and film

With ffmpeg, sound and film can be read, converted and cut: [`vcol ffmpeg`](../reference/cli/convert.md#vcol-ffmpeg).

## Licences and patents

These programs have licences of their own, and some formats are covered by patents in some countries. Which build you use and what you do with it is your decision and your responsibility. See [External programs](../legal/external-programs.md).

## Safety

They run as processes of their own, with a time limit, on copies in a temporary folder. Macros are switched off. They are large programs that read complicated files: keep them up to date, and do not give them files from strangers without need.

---

[Back to the overview](README.md)
