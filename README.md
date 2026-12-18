> **This is gPad (GentooPad):** Gentoo with a touch Wayland shell on the
> iPad mini 1, built on
> [Project Cascadia](https://github.com/rzxvx/Project-Cascadia) and carrying
> its full history (GPL-2.0, see `LICENSE`). Its own work is in
> [gentoopad/](gentoopad/README.md); the fixes it made to Cascadia's tree,
> and what upstream could take from them, are in
> [gentoopad/UPSTREAM.md](gentoopad/UPSTREAM.md). Everything below is
> upstream's README.

# gPad: Gentoo on an iPad

Using the [Project Cascadia](https://github.com/rzxvx/Project-Cascadia) work, Gentoo on an iPad Mini (A1432).
Why? Because long ago I got myself this iPad to read papers and the like, but even back then it was no longer supported by Apple. 
Nor were most Cydia applications supported for the versions the iPad Mini could run. This annoyed me and I decided back then that
one day I would get [Gentoo Linux](https://www.gentoo.org) running on that device out of spite. 

Thanks to [Project Cascadia](https://github.com/rzxvx/Project-Cascadia) the iPad is now not longer collecting dust, but being actively
used to develop my own UI for mobile devices, which is something necessary for another project I'm working on. I mainly intend to use 
the iPad for the purpose I had originally gotten it for. 

# Benefits of Gentoo

For my intended purposes I don't have to compile software often. If it takes a day or two, so what? Gentoo can be highly customized,
and with the correct compile flags the software can be optimized. QEMU/KVM/crossdev allows to compile on more powerful x86_64 hardware.
Also: for the meme!

Cascadia Discord: ![Discord](https://img.shields.io/discord/1564063823336579072?logo=discord)

GentooPad Discord: None, will never have one.

## License

GPL-2.0 ([LICENSE](LICENSE)) for every file that does not name a licence of
its own. A file's `SPDX-License-Identifier` header takes precedence over it.

- **The Mesa drivers are MIT**, like Mesa itself: the SGX543 driver
  (`devices/a5/mesa/files/`) and the G9P driver (`devices/a10/mesa/files/`),
  together with Cascadia's changes to Mesa's own files in each track's
  `mesa.patch`. Mesa builds that link LLVM (Apache-2.0) can ship them.
- Kernel files and patches carry the licence their headers name: mostly
  GPL-2.0-only, some dual GPL-2.0 or MIT. The SGX DRM UAPI header
  (`apple_sgx_drm.h`) is MIT, so that Mesa can carry the same file.
- Many GPU tools under `devices/*/tools/` are MIT by their headers.
