# zlib: reading gzip

Part of zlib (Jean-loup Gailly and Mark Adler, version 1.4 as stated in `zlib.h`, zlib licence, `LICENSE`):
only what is needed to read (inflate, gzread) and for the CRC. They are the same files RE:CUE 0.5.1 was
built with, and they are compiled with the same options
(`-DZ_PREFIX -DNO_GZCOMPRESS -DHAVE_UNISTD_H -D_FILE_OFFSET_BITS=64 -D_LARGEFILE64_SOURCE`): with the `z_`
prefix its symbols do not clash with the host's zlib.

Only the export uses it: the MPC's XPJ is a gzip. The Bounce XPJ is written uncompressed (stored blocks),
as in 0.5.1, and takes only the CRC from zlib.
