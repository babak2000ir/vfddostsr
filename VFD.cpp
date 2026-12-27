/* VFD.C - virtual A: drive for MS-DOS 6.22 (skeleton, read-only)
   Turbo C++ 3.0, SMALL model, stack checking OFF.
   VFD <dir>   load *.IMG (installs, or replaces the resident list)
   VFD /NEXT   mount the next image (F11 also advances)
   VFD /UNLOAD remove the TSR; VFD <dir> /DEBUG FAT forces FAT mode */
#include <dos.h>
#include <dir.h>
#include <io.h>
#include <fcntl.h>
#include <bios.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern unsigned _stklen = 4096;    /* keep the resident part small */
extern unsigned _heaplen = 2048;

#define MAXDISK 20
#define MAXRUNS  256
#define MUX     0xD7               /* our INT 2Fh ID */
#define SIG     0x5646
#define LABEL_SIG 0x5647
#define INFO_SIG 0x5648
#define HOTKEY_SIG 0x5649

enum { MODE_XMS, MODE_FAT };

struct Geo  { unsigned long size; unsigned char cyl, head, spt, type; };
struct Ext  { unsigned long lba; unsigned count; };
struct Disk {
    char name[13];
    unsigned char mode, cyl, head, spt, type;
    unsigned handle;               /* XMS mode */
    unsigned first, next;          /* FAT mode: extents [first,next) */
};
struct Resident {
    int count, current, changed;
    unsigned used;                 /* extents in use */
    unsigned hdHeads, hdSpt;
    struct Disk disk[MAXDISK];
    struct Ext ext[MAXRUNS];
};
struct ResidentInfo {
    unsigned pspSegment;
    unsigned old13Off, old13Seg, old2FOff, old2FSeg;
    unsigned own13Off, own13Seg, own2FOff, own2FSeg;
    unsigned old15Off, old15Seg, own15Off, own15Seg;
};
struct Regs { unsigned bp,di,si,ds,es,dx,cx,bx,ax,ip,cs,fl; };
struct Move { unsigned long len; unsigned sh; unsigned long so;
	      unsigned dh; unsigned long dof; };

static struct Geo geos[] = {
    {163840UL,40,1,8,1},  {184320UL,40,1,9,1},  {327680UL,40,2,8,1},
    {368640UL,40,2,9,1},  {737280UL,80,2,9,3},  {1228800UL,80,2,15,2},
    {1474560UL,80,2,18,4},{2949120UL,80,2,36,6}
};

static struct Resident res;
static struct Resident far *R;     /* our copy, or the resident one */
static struct ResidentInfo residentInfo;
static char diskLabels[MAXDISK][12];
static char far *labelTable;
static int forceFat;

#ifdef __cplusplus
typedef void interrupt (*isr)(...);
#else
typedef void interrupt (*isr)();
#endif

static isr old13, old2F, old15;

static void (far *xms)(void);
static struct Move mv;
static unsigned char lastStatus;
static unsigned char buf[2048], secbuf[512];
static unsigned long partStart;

/* ---------- XMS ---------- */
static int xmsInit(void)
{
    union REGS r; struct SREGS s;
    r.x.ax = 0x4300; int86(0x2F, &r, &r);
    if (r.h.al != 0x80) return 0;
    r.x.ax = 0x4310; int86x(0x2F, &r, &r, &s);
    xms = (void (far *)(void))MK_FP(s.es, r.x.bx);
    return 1;
}
static unsigned xmsLargestKB(void)
{
    unsigned k;
    asm { mov ah,8; mov bl,0; call dword ptr xms; mov k,ax }
    return k;
}
static int xmsAlloc(unsigned kb)   /* returns handle, 0 on failure */
{
    unsigned ok, h;
    asm { mov ah,9; mov dx,kb; call dword ptr xms; mov ok,ax; mov h,dx }
    return ok ? h : 0;
}
static void xmsFree(unsigned h)
{
    asm { mov ah,0Ah; mov dx,h; call dword ptr xms }
}
static int xmsMove(void)           /* moves what mv describes */
{
    unsigned ok;
    asm { mov si,offset mv; mov ah,0Bh; call dword ptr xms; mov ok,ax }
    return ok;
}

static void speakerBeep(void)
{
    unsigned char speaker;
    unsigned i;

    speaker = inportb(0x61);
    outportb(0x43, 0xB6);
    outportb(0x42, 0xA9);
    outportb(0x42, 0x04);
    outportb(0x61, speaker | 3);
    delay(200);
    outportb(0x61, speaker);
}

static void nextDisk(struct Resident far *r)
{
    int previous;

    if (!r->count) return;
    previous = r->current;
    r->current = (r->current + 1) % r->count;
    r->changed = 1;
    if (r->current != previous) speakerBeep();
}

/* ---------- resident code: no DOS or C library I/O here ---------- */
static void chain(struct Regs far *r, isr old)
{
    unsigned va=r->ax, vb=r->bx, vc=r->cx, vd=r->dx;
    unsigned vs=r->si, vi=r->di, ve=r->es, vf;
    asm {
        push es
        mov ax,ve
        mov es,ax
        mov ax,va
        mov bx,vb
        mov cx,vc
	mov dx,vd
        mov si,vs
        mov di,vi
        pushf
        call dword ptr old
        mov va,ax
        mov vb,bx
        mov vc,cx
        mov vd,dx
        mov vs,si
        mov vi,di
        mov ve,es
        pushf
	pop vf
        pop es
    }
    r->ax=va; r->bx=vb; r->cx=vc; r->dx=vd;
    r->si=vs; r->di=vi; r->es=ve; r->fl=vf;
}

static unsigned long toCHS(unsigned long lba)   /* returns CX:DX */
{
    unsigned s = (unsigned)(lba % res.hdSpt) + 1;
    unsigned long t = lba / res.hdSpt;
    unsigned h = (unsigned)(t % res.hdHeads);
    unsigned c = (unsigned)(t / res.hdHeads);
    unsigned cx = (c << 8) | ((c >> 2) & 0xC0) | s;
    return ((unsigned long)cx << 16) | (h << 8) | 0x80;
}

static int readSector(struct Disk *d, unsigned lba,
                      unsigned seg, unsigned off)
{
    if (d->mode == MODE_XMS) {
        mv.len = 512;
        mv.sh = d->handle; mv.so = (unsigned long)lba * 512;
        mv.dh = 0;         mv.dof = ((unsigned long)seg << 16) | off;
        return xmsMove();
    } else {
	unsigned i;
        for (i = d->first; i < d->next; i++) {
            if (lba < res.ext[i].count) {
                struct Regs h;
                unsigned long a = toCHS(res.ext[i].lba + lba);
                h.ax = 0x0201; h.bx = off; h.es = seg;
                h.cx = (unsigned)(a >> 16); h.dx = (unsigned)a;
                h.si = h.di = 0;
                chain((struct Regs far *)MK_FP(_SS, (unsigned)&h), old13);
                return !(h.fl & 1);
            }
            lba -= res.ext[i].count;
        }
	return 0;
    }
}

static void done(struct Regs far *r, unsigned char status)
{
    lastStatus = status;
    pokeb(0x40, 0x41, status);
    r->ax = (r->ax & 0x00FF) | ((unsigned)status << 8);
    if (status) r->fl |= 1; else r->fl &= ~1;
}

static void interrupt int13(unsigned bp, unsigned di, unsigned si,
    unsigned ds, unsigned es, unsigned dx, unsigned cx, unsigned bx,
    unsigned ax, unsigned ip, unsigned cs, unsigned fl)
{
    struct Regs far *r = (struct Regs far *)MK_FP(_SS, (unsigned)&bp);
    unsigned char fn = ax >> 8;
    struct Disk *d;

    if ((dx & 0xFF) != 0) { chain(r, old13); return; }   /* not A: */
    asm sti
    if (res.count == 0) { done(r, 0x80); return; }       /* not ready */
    d = &res.disk[res.current];

    if (res.changed && (fn == 0x02 || fn == 0x04 || fn == 0x16)) {
	res.changed = 0;
        if (fn != 0x16) r->ax &= 0xFF00;
        done(r, 0x06);
        return;
    }
    switch (fn) {
    case 0x00: case 0x16:
        done(r, 0); break;
    case 0x01: {
        unsigned char s = lastStatus;
        done(r, s); break;
    }
    case 0x02: case 0x04: {
	unsigned n = ax & 0xFF, i;
        unsigned c = (cx >> 8) | ((cx & 0xC0) << 2);
        unsigned s = cx & 0x3F, h = dx >> 8;
        unsigned lba, total = (unsigned)d->cyl * d->head * d->spt;
        if (!s || s > d->spt || h >= d->head || c >= d->cyl) {
            r->ax &= 0xFF00; done(r, 0x04); break;
        }
        lba = (c * d->head + h) * d->spt + s - 1;
        for (i = 0; i < n; i++) {
            if (lba + i >= total) break;
            if (fn == 0x02 && !readSector(d, lba + i, es + i * 32, bx))
                break;
        }
	r->ax = i;                       /* AL = sectors done */
        done(r, i == n ? 0 : 0x04);
        break;
    }
    case 0x03: case 0x05:
        r->ax &= 0xFF00; done(r, 0x03); break;   /* write protected */
    case 0x08:
        done(r, 0);
        r->ax = 0;
        r->bx = d->type;
        r->cx = ((d->cyl - 1) << 8) | d->spt;
        r->dx = ((d->head - 1) << 8) | 1;
        r->es = peek(0, 0x7A);                   /* INT 1Eh table */
	r->di = peek(0, 0x78);
        break;
    case 0x15:
        r->ax = 0x0200;                  /* floppy with change line */
        r->fl &= ~1;
        break;
    default:
        done(r, 0x01);
    }
}

static void interrupt int15(unsigned bp, unsigned di, unsigned si,
    unsigned ds, unsigned es, unsigned dx, unsigned cx, unsigned bx,
    unsigned ax, unsigned ip, unsigned cs, unsigned fl)
{
    struct Regs far *r = (struct Regs far *)MK_FP(_SS, (unsigned)&bp);
    unsigned char scan = ax & 0xFF;

    if ((ax >> 8) == 0x4F && (scan == 0x57 || scan == 0xD7)) {
        if (scan == 0x57) nextDisk((struct Resident far *)&res);
        r->fl &= ~1;
        return;
    }
    chain(r, old15);
}

static void interrupt int2F(unsigned bp, unsigned di, unsigned si,
    unsigned ds, unsigned es, unsigned dx, unsigned cx, unsigned bx,
    unsigned ax, unsigned ip, unsigned cs, unsigned fl)
{
    struct Regs far *r = (struct Regs far *)MK_FP(_SS, (unsigned)&bp);
    if (ax == ((MUX << 8) | 2)) {
        r->ax = (MUX << 8) | 0xFF;
        r->bx = INFO_SIG;
        r->es = FP_SEG((void far *)&residentInfo);
        r->di = FP_OFF((void far *)&residentInfo);
        return;
    }
    if (ax == ((MUX << 8) | 3)) {
        r->ax = (MUX << 8) | 0xFF;
        r->bx = HOTKEY_SIG;
        return;
    }
    if (ax == ((MUX << 8) | 1)) {
        r->ax = (MUX << 8) | 0xFF;
        r->bx = LABEL_SIG;
        r->es = FP_SEG((void far *)diskLabels);
        r->di = FP_OFF((void far *)diskLabels);
        return;
    }
    if (ax == (MUX << 8)) {
        r->ax = (MUX << 8) | 0xFF;
        r->bx = SIG;
        r->es = FP_SEG((void far *)&res);
        r->di = FP_OFF((void far *)&res);
        return;
    }
    chain(r, old2F);
}

/* ---------- transient code ---------- */
static void flushCaches(void);

static struct Resident far *findResident(void)
{
    union REGS r; struct SREGS s;
    r.x.ax = MUX << 8;
    int86x(0x2F, &r, &r, &s);
    if (r.h.al != 0xFF || r.x.bx != SIG) return 0;
    return (struct Resident far *)MK_FP(s.es, r.x.di);
}

static int residentHasHotkey(void)
{
    union REGS r;
    r.x.ax = (MUX << 8) | 3;
    int86(0x2F, &r, &r);
    return r.h.al == 0xFF && r.x.bx == HOTKEY_SIG;
}

static int unloadResident(struct Resident far *tsr,
                          struct ResidentInfo far *info)
{
    union REGS r; struct SREGS s;
    isr current13, current2F, current15, own13, own2F;
    isr previous13, previous2F, previous15;
    int i, hasXMS = 0, hasKeyboardHook;

    if (!tsr) {
        puts("VFD is not resident.");
        return 0;
    }
    if (!info) {
        puts("Cannot unload: this resident VFD has no unload metadata.");
        return 0;
    }
    current13 = getvect(0x13);
    current2F = getvect(0x2F);
    current15 = getvect(0x15);
    own13 = (isr)MK_FP(info->own13Seg, info->own13Off);
    own2F = (isr)MK_FP(info->own2FSeg, info->own2FOff);
    hasKeyboardHook = residentHasHotkey();
    if (current13 != own13 || current2F != own2F ||
        (hasKeyboardHook &&
         current15 != (isr)MK_FP(info->own15Seg, info->own15Off))) {
        puts("Cannot unload: another TSR is hooked above VFD.");
        return 0;
    }
    for (i = 0; i < tsr->count; i++)
        if (tsr->disk[i].mode == MODE_XMS) hasXMS = 1;
    if (hasXMS && !xmsInit()) {
        puts("Cannot unload: HIMEM.SYS is not available.");
        return 0;
    }

    flushCaches();
    for (i = 0; i < tsr->count; i++)
        if (tsr->disk[i].mode == MODE_XMS)
            xmsFree(tsr->disk[i].handle);
    previous13 = (isr)MK_FP(info->old13Seg, info->old13Off);
    previous2F = (isr)MK_FP(info->old2FSeg, info->old2FOff);
    if (hasKeyboardHook) {
        previous15 = (isr)MK_FP(info->old15Seg, info->old15Off);
        setvect(0x15, previous15);
    }
    setvect(0x13, previous13);
    setvect(0x2F, previous2F);

    r.h.ah = 0x49;
    s.es = info->pspSegment;
    int86x(0x21, &r, &r, &s);
    if (r.x.cflag) {
        puts("VFD was unhooked, but DOS could not release its memory.");
        return 0;
    }
    puts("VFD unloaded.");
    return 1;
}

static char far *findLabels(void)
{
    union REGS r; struct SREGS s;
    r.x.ax = (MUX << 8) | 1;
    int86x(0x2F, &r, &r, &s);
    if (r.h.al != 0xFF || r.x.bx != LABEL_SIG) return 0;
    return (char far *)MK_FP(s.es, r.x.di);
}

static struct ResidentInfo far *findResidentInfo(void)
{
    union REGS r; struct SREGS s;
    r.x.ax = (MUX << 8) | 2;
    int86x(0x2F, &r, &r, &s);
    if (r.h.al != 0xFF || r.x.bx != INFO_SIG) return 0;
    return (struct ResidentInfo far *)MK_FP(s.es, r.x.di);
}

static void flushCaches(void)
{
    union REGS r;
    bdos(0x0D, 0, 0);                        /* DOS disk reset */
    r.x.ax = 0x4A10; r.x.bx = 1; int86(0x2F, &r, &r);  /* SMARTDRV */
    r.x.ax = 0x4A10; r.x.bx = 2; int86(0x2F, &r, &r);
}

/* ---- FAT mode: map the file's sectors on hard disk C: ---- */
static int hdRead(unsigned long lba, void *p)
{
    unsigned long a = toCHS(lba);
    unsigned cx = (unsigned)(a >> 16), dx = (unsigned)a;
    return biosdisk(2, 0x80, dx >> 8, (cx >> 8) | ((cx & 0xC0) << 2),
                    cx & 0x3F, 1, p) == 0;
}

static int hdInit(void)
{
    union REGS r; int i;
    r.h.ah = 8; r.h.dl = 0x80; int86(0x13, &r, &r);
    if (r.x.cflag) return 0;
    res.hdHeads = r.h.dh + 1;            /* used by toCHS here */
    res.hdSpt = r.h.cl & 0x3F;
    R->hdHeads = res.hdHeads;            /* and by the TSR */
    R->hdSpt = res.hdSpt;
    if (biosdisk(2, 0x80, 0, 0, 1, 1, secbuf)) return 0;
    for (i = 0x1BE; i < 0x1FE; i += 16) {
        unsigned char t = secbuf[i + 4];
	if (secbuf[i] == 0x80 && (t == 1 || t == 4 || t == 6)) {
            partStart = *(unsigned long *)&secbuf[i + 8];
            return 1;
        }
    }
    return 0;
}

static unsigned long cached;
static int fatByte(unsigned long fat, unsigned long off)
{
    unsigned long lba = fat + off / 512;
    if (lba != cached) {
	if (!hdRead(lba, secbuf)) return -1;
        cached = lba;
    }
    return secbuf[(unsigned)(off % 512)];
}

static int mapFile(int fd, unsigned long size, struct Disk far *d)
{
    union REGS r; struct SREGS s;
    unsigned char far *sft, far *dpb;
    unsigned cl, spc, maxcl, used = R->used, sectors = size / 512;
    unsigned long fat, data, last = 0, lastLen = 0;

    if (!hdInit()) return 0;
    r.x.ax = 0x1220; r.x.bx = fd; int86x(0x2F, &r, &r, &s);
    if (r.x.cflag) return 0;
    r.x.bx = *(unsigned char far *)MK_FP(s.es, r.x.di);
    r.x.ax = 0x1216; int86x(0x2F, &r, &r, &s);   /* SFT entry */
    if (r.x.cflag) return 0;
    sft = (unsigned char far *)MK_FP(s.es, r.x.di);
    dpb = *(unsigned char far * far *)(sft + 7);
    if (dpb[0] != 2) return 0;                   /* C: only */

    cl    = *(unsigned far *)(sft + 0x0B);
    spc   = dpb[4] + 1;
    fat   = partStart + *(unsigned far *)(dpb + 6);
    data  = partStart + *(unsigned far *)(dpb + 0x0B);
    maxcl = *(unsigned far *)(dpb + 0x0D);
    cached = 0;
    d->first = used;

    while (sectors) {
        unsigned long lba, off;
        unsigned n = sectors < spc ? sectors : spc;
        int lo, hi;
        if (cl < 2 || cl > maxcl) return 0;
        lba = data + (unsigned long)(cl - 2) * spc;
        if (used > d->first && last + lastLen == lba) {
            R->ext[used - 1].count += n;
	    lastLen += n;
        } else {
	    if (used == MAXRUNS) return 0;
            R->ext[used].lba = lba;
            R->ext[used].count = n;
            used++; last = lba; lastLen = n;
        }
        sectors -= n;
        if (!sectors) break;
        off = maxcl < 4086 ? cl + cl / 2 : cl * 2UL;
        lo = fatByte(fat, off); hi = fatByte(fat, off + 1);
        if (lo < 0 || hi < 0) return 0;
        if (maxcl >= 4086)      cl = lo | (hi << 8);
	else if (cl & 1)        cl = (lo >> 4) | (hi << 4);
        else                    cl = lo | ((hi & 0x0F) << 8);
    }
    /* safety check: BIOS and DOS must see the same first sector */
    if (lseek(fd, 0L, SEEK_SET) != 0 || read(fd, buf, 512) != 512 ||
        !hdRead(R->ext[d->first].lba, secbuf) ||
        memcmp(buf, secbuf, 512) != 0) return 0;
    d->next = used;
    R->used = used;
    return 1;
}

/* ---- loading ---- */
static int loadXMS(int fd, unsigned long size, struct Disk far *d)
{
    unsigned long off;
    unsigned kb = (unsigned)(size / 1024), h;

    if (xmsLargestKB() < kb || (h = xmsAlloc(kb)) == 0) return 0;
    for (off = 0; off < size; off += sizeof(buf)) {
        if (read(fd, buf, sizeof(buf)) != sizeof(buf)) break;
        mv.len = sizeof(buf);
        mv.sh = 0; mv.so = (unsigned long)(void far *)buf;
        mv.dh = h; mv.dof = off;
        if (!xmsMove()) break;
    }
    if (off < size) { xmsFree(h); return 0; }
    d->handle = h;
    return 1;
}

static int readDiskLabel(int fd, unsigned long size, char far *label);

static void loadOne(char *path, char *name)
{
    struct Disk far *d = &R->disk[R->count];
    unsigned long size;
    int i, fd = open(path, O_RDONLY | O_BINARY);

    if (fd < 0) { printf("  %-12s cannot open\n", name); return; }
    size = filelength(fd);
    for (i = 0; i < 8 && geos[i].size != size; i++) ;
    if (i == 8) {
        printf("  %-12s skipped: unknown size\n", name);
        close(fd); return;
    }
    d->cyl = geos[i].cyl; d->head = geos[i].head;
    d->spt = geos[i].spt; d->type = geos[i].type;
    _fstrcpy(d->name, name);
    if (labelTable &&
        !readDiskLabel(fd, size, labelTable + R->count * 12))
        printf("  %-12s warning: disk label unreadable\n", name);

    if (!forceFat && loadXMS(fd, size, d)) d->mode = MODE_XMS;
    else if (mapFile(fd, size, d)) d->mode = MODE_FAT;
    else {
        printf("  %-12s skipped: cannot map in %s mode\n", name,
               forceFat ? "FAT" : "XMS or FAT");
	close(fd); return;
    }
    printf("  %-12s %s\n", name, d->mode == MODE_XMS ? "XMS" : "FAT");
    close(fd);
    R->count++;
}

static int byName(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

static int readDiskLabel(int fd, unsigned long size, char far *label)
{
    unsigned reserved, fats, rootEntries, fatSectors;
    unsigned rootSectors, sector, entry, end, i;
    unsigned long rootStart, offset;
    char bootLabel[12];
    int found = 0, done = 0, ok = 1;

    _fstrcpy(label, "NO LABEL");
    strcpy(bootLabel, "NO LABEL");
    if (lseek(fd, 0L, SEEK_SET) != 0 || read(fd, buf, 512) != 512) {
        lseek(fd, 0L, SEEK_SET);
        return 0;
    }
    if (buf[38] == 0x29) {
        for (i = 0; i < 11; i++) bootLabel[i] = buf[43 + i];
        end = 11;
        while (end && bootLabel[end - 1] == ' ') end--;
        bootLabel[end] = 0;
    }

    if (buf[11] == 0 && buf[12] == 2) {
        reserved = *(unsigned *)&buf[14];
        fats = buf[16];
        rootEntries = *(unsigned *)&buf[17];
        fatSectors = *(unsigned *)&buf[22];
        rootStart = reserved + (unsigned long)fats * fatSectors;
        rootSectors = (rootEntries * 32UL + 511) / 512;

        if (rootEntries && fats && fatSectors &&
            rootStart + rootSectors <= size / 512) {
            for (sector = 0; sector < rootSectors && !done && !found;
                 sector++) {
                offset = (rootStart + sector) * 512UL;
                if (lseek(fd, (long)offset, SEEK_SET) != (long)offset ||
                    read(fd, buf, 512) != 512) {
                    ok = 0;
                    break;
                }
                for (entry = 0; entry < 16 &&
                     sector * 16 + entry < rootEntries; entry++) {
                    i = entry * 32;
                    if (buf[i] == 0) { done = 1; break; }
                    if (buf[i] != 0xE5 && (buf[i + 11] & 0x08)) {
                        end = 11;
                        while (end && buf[i + end - 1] == ' ') end--;
                        for (i = 0; i < end; i++)
                            label[i] = buf[entry * 32 + i];
                        label[end] = 0;
                        found = 1;
                        break;
                    }
                }
            }
        }
    }

    if (!found && bootLabel[0] && stricmp(bootLabel, "NO NAME") != 0)
        _fstrcpy(label, bootLabel);
    if (lseek(fd, 0L, SEEK_SET) != 0) ok = 0;
    return ok;
}

static int scan(const char *dir, char names[][13], char *path)
{
    struct ffblk f;
    int n = 0, len = strlen(dir), more;
    strcpy(path, dir);
    if (dir[len - 1] != '\\' && dir[len - 1] != ':') strcat(path, "\\");
    len = strlen(path);
    strcpy(path + len, "*.IMG");
    for (more = findfirst(path, &f, 0); !more && n < MAXDISK;
         more = findnext(&f))
        strcpy(names[n++], f.ff_name);
    path[len] = 0;
    qsort(names, n, 13, byName);
    return n;
}

static void unmountAll(void)
{
    int i, n = R->count;
    R->count = 0;                 /* drive reports "not ready" */
    for (i = 0; i < n; i++)
        if (R->disk[i].mode == MODE_XMS) xmsFree(R->disk[i].handle);
    R->current = 0;
    R->used = 0;
}

static void help(struct Resident far *tsr, char far *labels)
{
    int i, allXMS = 1, allFAT = 1;
    char far *volume;

    puts("VFD - virtual floppy drive A:\n"
         "  VFD <directory>   load all *.IMG files\n"
         "  VFD /NEXT         mount the next image (or press F11)\n"
         "  VFD /UNLOAD       remove VFD from memory\n"
         "  VFD <directory> /DEBUG FAT  force FAT mode\n"
         "  VFD /DEBUG FAT <directory>  force FAT mode");
    if (!tsr) {
        puts("VFD is not resident.");
        return;
    }
    puts("VFD is resident.");
    if (!tsr->count) {
        puts("No disks loaded.");
        return;
    }
    for (i = 0; i < tsr->count; i++) {
        if (tsr->disk[i].mode != MODE_XMS) allXMS = 0;
        if (tsr->disk[i].mode != MODE_FAT) allFAT = 0;
    }
    if (allXMS) puts("Mode: XMS");
    else if (allFAT) puts("Mode: FAT");
    else puts("Mode: mixed (mode shown per disk)");
    puts("Disks:");
    puts("#\tDisk Label\tFile Name\tMode");
    for (i = 0; i < tsr->count; i++) {
        volume = labels ? labels + i * 12 : (char far *)"unavailable";
        printf("%c%d\t%-11Fs\t%-12Fs\t%s\n",
               i == tsr->current ? '*' : ' ', i + 1,
               volume, tsr->disk[i].name,
               tsr->disk[i].mode == MODE_XMS ? "XMS" : "FAT");
    }
}

static void printFooter(void)
{
    puts("VFD by Babak v1.0 (https://github.com/babak2000ir/vfddostsr)");
    fflush(stdout);
}

static int vfdMain(int argc, char *argv[])
{
    static char names[MAXDISK][13];
    char dir[96], path[128];
    struct Resident far *tsr;
    struct ResidentInfo far *info;
    int i, n, dirArg = 1;

    tsr = findResident();
    info = tsr ? findResidentInfo() : 0;
    labelTable = tsr ? findLabels() : (char far *)diskLabels;
    if (argc == 2 && stricmp(argv[1], "/UNLOAD") == 0)
        return unloadResident(tsr, info) ? 0 : 1;
    if (argc == 2 && stricmp(argv[1], "/NEXT") == 0) {
        if (!tsr || !tsr->count) { puts("Nothing mounted."); return 1; }
        flushCaches();
        nextDisk(tsr);
        printf("A: = %Fs (%d/%d)\n", tsr->disk[tsr->current].name,
               tsr->current + 1, tsr->count);
        return 0;
    }
    if (argc == 4 && stricmp(argv[1], "/DEBUG") == 0 &&
        stricmp(argv[2], "FAT") == 0) {
        dirArg = 3;
        forceFat = 1;
    } else if (argc == 4 && stricmp(argv[2], "/DEBUG") == 0 &&
               stricmp(argv[3], "FAT") == 0) {
        dirArg = 1;
        forceFat = 1;
    } else if (argc != 2) {
        help(tsr, labelTable); return 1;
    }
    if (argc == 2 && stricmp(argv[1], "/DEBUG") == 0) {
        help(tsr, labelTable); return 1;
    }
    if (argv[dirArg][0] == '/' || strlen(argv[dirArg]) >= sizeof(dir)) {
	help(tsr, labelTable); return 1;
    }
    if (tsr && !residentHasHotkey()) {
        puts("Resident VFD lacks F11 support; unload it before installing this version.");
        return 1;
    }
    strcpy(dir, argv[dirArg]);
    if (!forceFat && !xmsInit()) { puts("HIMEM.SYS not loaded."); return 1; }
    if (forceFat && tsr) {
        for (i = 0; i < tsr->count; i++)
            if (tsr->disk[i].mode == MODE_XMS) break;
        if (i < tsr->count && !xmsInit()) {
            puts("HIMEM.SYS not loaded; cannot replace XMS disks.");
            return 1;
        }
    }
    n = scan(dir, names, path);
    if (!n) { puts("No .IMG files found."); return 1; }

    flushCaches();                /* before A: changes under DOS */
    R = tsr ? tsr : (struct Resident far *)&res;
    if (tsr) unmountAll();

    i = strlen(path);
    {
	int k;
	for (k = 0; k < n; k++) {
	    strcpy(path + i, names[k]);
	    loadOne(path, names[k]);
	}
    }
    R->changed = 1;
    if (!R->count) { puts("Nothing could be loaded."); return 1; }
    printf("A: = %Fs (1/%d)\n", R->disk[0].name, R->count);
    if (tsr) return 0;            /* resident copy already updated */

    old13 = getvect(0x13);
    old2F = getvect(0x2F);
    old15 = getvect(0x15);
    residentInfo.pspSegment = _psp;
    residentInfo.old13Off = FP_OFF(old13); residentInfo.old13Seg = FP_SEG(old13);
    residentInfo.old2FOff = FP_OFF(old2F); residentInfo.old2FSeg = FP_SEG(old2F);
    residentInfo.old15Off = FP_OFF(old15); residentInfo.old15Seg = FP_SEG(old15);
    setvect(0x2F, (isr)int2F);
    setvect(0x13, (isr)int13);
    setvect(0x15, (isr)int15);
    residentInfo.own13Off = FP_OFF(getvect(0x13));
    residentInfo.own13Seg = FP_SEG(getvect(0x13));
    residentInfo.own2FOff = FP_OFF(getvect(0x2F));
    residentInfo.own2FSeg = FP_SEG(getvect(0x2F));
    residentInfo.own15Off = FP_OFF(getvect(0x15));
    residentInfo.own15Seg = FP_SEG(getvect(0x15));
    freemem(peek(_psp, 0x2C));    /* release environment */
    printFooter();
    keep(0, _SS + (_SP + 512) / 16 - _psp);
    return 0;
}

int main(int argc, char *argv[])
{
    int result;

    result = vfdMain(argc, argv);
    printFooter();
    return result;
}