# gw2doc bauen:  make           Linux (gcc, zlib)
#                make windows   Windows-Programm mit MinGW-w64
SRC = main.c gwfile.c gwimage.c gwzip.c out_docx.c out_odt.c
CFLAGS = -O2 -Wall -Wextra -I. -Icore
gw2doc: $(SRC) gwfile.h gwzip.h gwshape.h geosoffs.h gwlayout.c gwshape.c shpdocx.c shpodt.c core/gwexp.c core/gwexp.h core/gwutil.c core/gwdocx.c core/gwodt.c
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDFLAGS) -lz -lm
windows: $(SRC)
	x86_64-w64-mingw32-windres gw2doc.rc -O coff -o gw2doc.res
	x86_64-w64-mingw32-gcc $(CFLAGS) -mwindows -static -s -o gw2doc.exe $(SRC) gw2doc.res -lz -lcomdlg32 -lgdi32
