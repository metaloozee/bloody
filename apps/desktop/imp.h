#pragma once
#include <gtk/gtk.h>

enum Imp {
  BITE = 1, PIP, BRAMBLE, DROWSE, CROWN, FIZZ, ROOK, PETAL, DASH, ORACLE, IMP, JINX
};

extern const char *const portraits[JINX];
GtkWidget *imp_new(int size);
void set_look(GtkWidget *widget, enum Imp look);
