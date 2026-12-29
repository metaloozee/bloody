#include "../apps/desktop/imp.c"

static void settles(Portrait *p) {
  for (int frame = 0; frame < 180; frame++) {
    if (!advance(p, p->last + 16667)) {
      for (int i = 0; i < AXES; i++)
        g_assert_cmpfloat_with_epsilon(p->pose.position[i], resting[i], .0011f);
      g_assert_cmpfloat(p->pose.wink, ==, 0);
      g_assert_cmpfloat(p->pose.expression, ==, 0);
      return;
    }
  }
  g_error("%s did not settle", portraits[p->pose.look - 1]);
}

static void release_after_drag(enum Imp look) {
  Portrait p = {.pose.look = look};
  reset(&p);
  stretch(&p, .35f, -.24f);
  for (int i = 0; i < 20; i++)
    advance(&p, p.last + 16667);
  g_assert_cmpfloat(p.pose.position[DROP_SIZE], >, .9f);
  g_assert_cmpfloat(p.pose.position[STRETCH], >, .08f);
  g_assert_cmpfloat(p.pose.position[YAW], >, .8f);
  stretch(&p, -2, 1);
  advance(&p, p.last + 500000);
  g_assert_cmpfloat(p.pose.position[LEAN], >=, -.275f);
  memcpy(p.target, resting, sizeof(resting));
  settles(&p);
}

int main(void) {
  for (enum Imp look = 1; look <= JINX; look++) {
    Portrait p = {.pose.look = look};
    reset(&p);
    p.last = p.reaction = 1000000;
    gboolean changed = FALSE;
    for (int i = 0; i < 60; i++) {
      advance(&p, p.last + 16667);
      for (int k = 0; k < AXES; k++)
        if (fabsf(p.pose.position[k] - resting[k]) > .03f)
          changed = TRUE;
    }
    g_assert_true(changed);
    settles(&p);
    release_after_drag(look);
  }
  Pose wink = {.look = IMP};
  react(&wink, 260);
  Vec red = {1, 0, 0};
  g_assert_cmpfloat(face(&wink, (Vec){-.285, -.19, .6}, red).y, <, .1f);
  g_assert_cmpfloat(face(&wink, (Vec){.285, -.19, .6}, red).y, >, .8f);
}
