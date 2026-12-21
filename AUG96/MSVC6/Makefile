# Microsoft Visual C++ 6.0 NMAKE makefile for AUG96 (Aug/96)
# Run from this directory after VCVARS32.BAT has been executed.

CC = cl
CFLAGS = /nologo /W3 /O2 /TC
OUTDIR = ..\BIN\WIN32

all: "$(OUTDIR)\JAM.EXE" "$(OUTDIR)\UNJAM.EXE"

"$(OUTDIR)":
	-@if not exist "$(OUTDIR)" mkdir "$(OUTDIR)"

"$(OUTDIR)\JAM.EXE": ..\SRC\JAM.C "$(OUTDIR)"
	$(CC) $(CFLAGS) /Fe"$(OUTDIR)\JAM.EXE" /Fo"$(OUTDIR)\JAM.OBJ" ..\SRC\JAM.C

"$(OUTDIR)\UNJAM.EXE": ..\SRC\UNJAM.C "$(OUTDIR)"
	$(CC) $(CFLAGS) /Fe"$(OUTDIR)\UNJAM.EXE" /Fo"$(OUTDIR)\UNJAM.OBJ" ..\SRC\UNJAM.C

clean:
	-@if exist "$(OUTDIR)\JAM.EXE" del /q "$(OUTDIR)\JAM.EXE"
	-@if exist "$(OUTDIR)\JAM.OBJ" del /q "$(OUTDIR)\JAM.OBJ"
	-@if exist "$(OUTDIR)\UNJAM.EXE" del /q "$(OUTDIR)\UNJAM.EXE"
	-@if exist "$(OUTDIR)\UNJAM.OBJ" del /q "$(OUTDIR)\UNJAM.OBJ"
