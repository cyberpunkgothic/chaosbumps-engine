/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * vfwdec - test oracle: decode video frames with an original Video for Windows codec DLL (e.g. Intel's
 * IR32_32.DLL from the Win95 reference image), calling its DriverProc directly: nothing is installed or
 * registered.  Must be built as a 32-bit program (the codecs are 32-bit):
 *
 *     cl /nologo /O1 vfwdec.c        (x86 developer prompt)
 *
 *     vfwdec CODEC.DLL BIH.bin OUTDIR IN1.bin [IN2.bin ...]
 *     vfwdec CODEC.DLL BIH.bin OUTDIR LIST.txt         (one input file per line)
 *
 * BIH.bin = the 40-byte BITMAPINFOHEADER of the stream; INn.bin = one compressed frame each, in order (start
 * from a key frame).  Writes OUTDIR/out_NNNN.bmp (24-bit) and prints the codec's result per frame.
 * The codec DLL is not part of this project; take it from your own Windows 95 install.
 */
#include <windows.h>
#include <vfw.h>
#include <stdio.h>
#include <stdlib.h>

typedef LRESULT (WINAPI *DRVPROC)(DWORD_PTR, HDRVR, UINT, LPARAM, LPARAM);

static void *slurp(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    void *p;
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(1); }
    fseek(f, 0, SEEK_END); *len = ftell(f); fseek(f, 0, SEEK_SET);
    p = malloc(*len ? *len : 1);
    fread(p, 1, *len, f); fclose(f);
    return p;
}

int main(int argc, char **argv)
{
    HMODULE dll; DRVPROC dp; ICOPEN ico = {0}; DWORD_PTR id; long n;
    BITMAPINFOHEADER *bin, bout; ICDECOMPRESS icd; unsigned char *pix; int i; LRESULT r;
    if (argc < 5) { fprintf(stderr, "vfwdec CODEC.DLL BIH.bin OUTDIR IN.bin...\n"); return 2; }
    dll = LoadLibraryA(argv[1]);
    if (!dll) { fprintf(stderr, "LoadLibrary failed (%lu)\n", GetLastError()); return 1; }
    dp = (DRVPROC)GetProcAddress(dll, "DriverProc");
    if (!dp) { fprintf(stderr, "no DriverProc\n"); return 1; }
    dp(0, (HDRVR)1, DRV_LOAD, 0, 0);
    dp(0, (HDRVR)1, DRV_ENABLE, 0, 0);
    ico.dwSize = sizeof ico; ico.fccType = ICTYPE_VIDEO; ico.dwFlags = ICMODE_DECOMPRESS;
    bin = (BITMAPINFOHEADER *)slurp(argv[2], &n);
    ico.fccHandler = bin->biCompression;
    id = (DWORD_PTR)dp(0, (HDRVR)1, DRV_OPEN, 0, (LPARAM)&ico);
    if (!id) { fprintf(stderr, "DRV_OPEN failed\n"); return 1; }
    bout = *bin; bout.biCompression = BI_RGB; bout.biBitCount = 24;
    bout.biSizeImage = ((bout.biWidth * 3 + 3) & ~3) * abs(bout.biHeight);
    r = dp(id, (HDRVR)1, ICM_DECOMPRESS_QUERY, (LPARAM)bin, (LPARAM)&bout);
    printf("query %ld\n", (long)r);
    r = dp(id, (HDRVR)1, ICM_DECOMPRESS_BEGIN, (LPARAM)bin, (LPARAM)&bout);
    printf("begin %ld\n", (long)r);
    pix = (unsigned char *)calloc(1, bout.biSizeImage);
    if (argc == 5 && strlen(argv[4]) > 4 && !_stricmp(argv[4] + strlen(argv[4]) - 4, ".txt")) {
        /* LIST.txt: one input file name per line (avoids the command-line length limit) */
        FILE *lf = fopen(argv[4], "r"); char line[MAX_PATH]; int cap = 1024;
        if (!lf) { fprintf(stderr, "cannot open %s\n", argv[4]); return 1; }
        char **nv = (char **)malloc(sizeof(char *) * cap);
        memcpy(nv, argv, sizeof(char *) * 4); argv = nv; argc = 4;   /* keep DLL, BIH, OUTDIR */
        while (fgets(line, sizeof line, lf)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!*line) continue;
            if (argc == cap) argv = (char **)realloc(argv, sizeof(char *) * (cap *= 2));
            argv[argc++] = _strdup(line);
        }
        fclose(lf);
    }
    for (i = 4; i < argc; i++) {
        long len; void *data = slurp(argv[i], &len); char out[MAX_PATH]; FILE *f;
        BITMAPFILEHEADER fh = {0};
        BITMAPINFOHEADER in = *bin;
        in.biSizeImage = len;
        /* the output buffer is NOT cleared between frames: like the game's screen buffer, it keeps the
           previous picture, and the codec may repaint only what changed */
        memset(&icd, 0, sizeof icd);
        icd.lpbiInput = &in; icd.lpInput = data; icd.lpbiOutput = &bout; icd.lpOutput = pix;
        r = dp(id, (HDRVR)1, ICM_DECOMPRESS, (LPARAM)&icd, sizeof icd);
        printf("%s -> %ld\n", argv[i], (long)r);
        sprintf(out, "%s\\out_%04d.bmp", argv[3], i - 4);
        f = fopen(out, "wb");
        fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof bout; fh.bfSize = fh.bfOffBits + bout.biSizeImage;
        fwrite(&fh, sizeof fh, 1, f); fwrite(&bout, sizeof bout, 1, f); fwrite(pix, 1, bout.biSizeImage, f);
        fclose(f); free(data);
    }
    dp(id, (HDRVR)1, ICM_DECOMPRESS_END, 0, 0);
    dp(id, (HDRVR)1, DRV_CLOSE, 0, 0);
    return 0;
}
