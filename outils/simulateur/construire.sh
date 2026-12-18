#!/bin/sh
# Construit le simulateur PC (800x480) : ./construire.sh puis ./sim dossier_images
set -e
K=../../kiwi_console
mkdir -p obj
for c in $K/src/ft8/*.c $K/src/helix_aac/*.c; do
  o=obj/$(basename $c .c).o
  [ -f $o ] && [ $o -nt $c ] || gcc -O2 -c -I$K/src/helix_aac -I$K/src/ft8 $c -o $o
done
g++ -std=c++17 -O2 -w -I$K sim_main.cpp \
  $K/gfx.cpp $K/polices.cpp $K/polices_x2.cpp $K/interface.cpp $K/kiwi.cpp $K/fm.cpp $K/fmliste.cpp \
  $K/owrxliste.cpp $K/vhf.cpp $K/geo.cpp $K/audio.cpp $K/cascade.cpp $K/serveurs.cpp $K/stations.cpp \
  $K/decodeurs.cpp $K/moteur.cpp $K/reglages.cpp $K/quoi.cpp $K/ft8.cpp $K/nr.cpp $K/webradio.cpp $K/am_sures.cpp $K/iq_local.cpp \
  obj/*.o -o sim -lm -lpthread
