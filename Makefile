# Compilation croisée depuis Linux vers Windows XP SP3 32 bits
CC      = i686-w64-mingw32-gcc-win32
WINDRES = i686-w64-mingw32-windres
OBJDUMP = LC_ALL=C i686-w64-mingw32-objdump
CFLAGS  = -O2 -Wall -Wextra -march=i686 -D_WIN32_WINNT=0x0501
LDFLAGS = -static -s -Wl,--major-os-version,5 -Wl,--minor-os-version,1
EXES    = BA63-Studio.exe ba63.exe

all: $(EXES)

BA63-Studio.exe: studio.c moteur.c moteur.h studio.h police.h studio.res
	$(CC) $(CFLAGS) -DUNICODE -mwindows $(LDFLAGS) -Wl,--subsystem,windows:5.01 \
	  -o $@ studio.c moteur.c studio.res -lcomctl32 -lcomdlg32

studio.res: studio.rc studio.h studio.ico studio.manifest
	$(WINDRES) -c 65001 -O coff -o $@ $<

ba63.exe: ba63.c moteur.c moteur.h
	$(CC) $(CFLAGS) $(LDFLAGS) -Wl,--subsystem,console:5.01 -o $@ ba63.c moteur.c

# À relancer seulement après une modification de ressources.py (demande python3-pil)
ressources:
	python3 ressources.py

# Compare les fonctions importées à la liste de celles présentes dans XP SP3
verif: $(EXES)
	@for e in $(EXES); do \
	  echo "== $$e"; \
	  $(OBJDUMP) -p $$e | grep -E '^M(ajor|inor)Subsystem|DLL Name'; \
	  $(OBJDUMP) -p $$e | awk '$$1 ~ /^[0-9a-f]+$$/ && $$2 == "<none>" {print $$NF}' \
	    | LC_ALL=C sort -u > imports.tmp; \
	  test -s imports.tmp || exit 1; \
	  grep -v '^#' imports-xp.txt | LC_ALL=C sort -u | LC_ALL=C comm -23 imports.tmp - > inconnus.tmp; \
	  if [ -s inconnus.tmp ]; then echo "À VÉRIFIER, hors liste XP :"; cat inconnus.tmp; exit 1; fi; \
	  echo "OK : $$(wc -l < imports.tmp) fonctions, toutes dans la liste XP SP3"; \
	done; rm -f imports.tmp inconnus.tmp

clean:
	rm -f $(EXES) studio.res imports.tmp inconnus.tmp

.PHONY: all ressources verif clean
