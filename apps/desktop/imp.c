#include "imp.h"
#include <math.h>

const char *const portraits[JINX] = {
    "Bite", "Pip", "Bramble", "Drowse", "Crown", "Fizz",
    "Rook", "Petal", "Dash", "Oracle", "Imp", "Jinx"};

typedef struct {
  unsigned color;
  float width, height, horn_x, horn_y, horn_z, tip, frequency, damping;
} Model;

static const Model models[] = {
    [IMP] = {0xed1031, .79, .68, .72, .77, .05, .07, 18, 5},
    [PIP] = {0xff454b, .69, .72, .47, .63, .05, .145, 22, 4},
    [BRAMBLE] = {0xb01030, .81, .62, .89, .40, .05, .05, 30, 6},
    [DROWSE] = {0x992349, .84, .55, .69, .34, -.28, .19, 11, 4},
    [CROWN] = {0xd30b27, .76, .67, .64, .65, .05, .065, 17, 8},
    [FIZZ] = {0xff5634, .73, .64, .605, .59, .05, .195, 26, 4},
    [ROOK] = {0x89102d, .80, .71, .41, .69, .05, .095, 20, 8},
    [PETAL] = {0xff4166, .73, .66, .24, .78, -.155, .16, 14, 5},
    [DASH] = {0xe92918, .77, .59, .88, .50, -.49, .052, 28, 7},
    [ORACLE] = {0xa30d51, .735, .70, .54, .67, .05, .072, 12, 5},
    [BITE] = {0xce1321, .82, .61, .63, .52, .05, .12, 23, 6},
    [JINX] = {0xed2454, .74, .68, .70, .70, .05, .085, 16, 3.6}};

enum Axis { STRETCH, LEAN, SWAY, LIFT, YAW, PITCH, DROP_X, DROP_Y, DROP_SIZE, AXES };
typedef struct {
  enum Imp look;
  float position[AXES], wink, expression;
} Pose;

typedef struct { float x, y, z; } Vec;

static float square(float x) { return x * x; }
static float unit(float x) { return CLAMP(x, 0.f, 1.f); }
static float length(Vec v) { return sqrtf(square(v.x) + square(v.y) + square(v.z)); }
static Vec offset(Vec a, Vec b, float f) {
  return (Vec){a.x + b.x * f, a.y + b.y * f, a.z + b.z * f};
}

typedef struct {
  Vec base, axis;
  float radius, slope, taper, height, blend;
} Horn;

static Horn horn(Vec base, Vec tip, float r, float end, float blend) {
  Vec axis = offset(tip, base, -1);
  float height = length(axis), slope = (r - end) / height;
  return (Horn){base, {axis.x / height, axis.y / height, axis.z / height},
                r, slope, slope / sqrtf(1 - square(slope)), height, blend};
}

static float merge(float a, float b, float k) {
  float overlap = k - fabsf(a - b);
  return MIN(a, b) - (overlap > 0 ? square(overlap) / (4 * k) : 0);
}

static float sculpt(float d, Vec p, const Horn *h) {
  Vec v = offset(p, h->base, -1);
  float z = v.x * h->axis.x + v.y * h->axis.y + v.z * h->axis.z;
  float t = z - length(offset(v, h->axis, -z)) * h->taper;
  t = CLAMP(t, 0, h->height);
  return merge(d, length(offset(v, h->axis, -t)) - h->radius + h->slope * t, h->blend);
}

typedef struct {
  const Pose *pose;
  float sy, cy, sp, cp, scale;
  Horn left, right, crest, spike;
} Scene;

static Scene scene(const Pose *pose) {
  const Model *m = &models[pose->look];
  const float *p = pose->position;
  Vec base = {pose->look == PETAL ? .31 : .41, .166, -.04};
  Scene s = {.pose = pose, .sy = sinf(p[YAW]), .cy = cosf(p[YAW]),
             .sp = -sinf(p[PITCH]), .cp = cosf(p[PITCH]), .scale = sqrtf(1 + p[STRETCH])};
  s.left = s.right = horn(base, (Vec){m->horn_x, m->horn_y, m->horn_z}, .30, m->tip, .20);
  if (pose->look == JINX)
    s.left = horn(base, (Vec){.78, .27, -.15}, .30, m->tip, .20);
  if (pose->look == CROWN || pose->look == ORACLE || pose->look == BRAMBLE) {
    float y = pose->look == CROWN ? .90 : pose->look == ORACLE ? .60 : .76;
    s.crest = horn((Vec){0, .26, 0}, (Vec){0, y, -.02}, .285, pose->look == ORACLE ? .112 : .055, .135);
  }
  if (pose->look == BRAMBLE || pose->look == BITE)
    s.spike = horn((Vec){.54, .02, -.01}, (Vec){.907, -.067, -.07}, .195, .043, .125);
  if (pose->look == ROOK)
    s.spike = horn((Vec){.49, .23, 0}, (Vec){.84, .57, -.03}, .225, .05, .10);
  if (pose->look == DASH)
    s.spike = horn((Vec){.36, .18, .04}, (Vec){.72, .75, -.36}, .229, .032, .095);
  return s;
}

static Vec local(const Scene *s, Vec v) {
  const float *p = s->pose->position;
  v.y -= p[LIFT];
  v.x = (v.x - p[LEAN] * (v.y + .35f)) * s->scale;
  v.y /= 1 + p[STRETCH];
  v.z *= s->scale;
  if (v.y > 0)
    v.x -= p[SWAY] * square(v.y);
  float z = v.z * s->cp - v.y * s->sp;
  return (Vec){v.x * s->cy - z * s->sy, v.y * s->cp + v.z * s->sp, v.x * s->sy + z * s->cy};
}

static float distance_to_imp(const Scene *s, Vec point) {
  Vec v = local(s, point);
  const Model *m = &models[s->pose->look];
  const Horn *ear = v.x < 0 ? &s->left : &s->right;
  v.x = fabsf(v.x);
  float d = (length((Vec){v.x / m->width, (v.y + .11f) / m->height, v.z / .716f}) - 1) * .54f;
  d = sculpt(d, v, ear);
  if (s->crest.height)
    d = sculpt(d, v, &s->crest);
  if (s->spike.height)
    d = sculpt(d, v, &s->spike);
  if (s->pose->look == PIP)
    d = merge(d, length(offset(v, (Vec){.478, .787, .05}, -1)) - .158f, .075f);
  if (s->pose->look == ORACLE)
    d = merge(d, length(offset(v, (Vec){0, .917, 0}, -1)) - .077f, .058f);
  const float *p = s->pose->position;
  if (p[DROP_SIZE] > .001f) {
    Vec center = {p[DROP_X], p[DROP_Y], .32};
    d = merge(d, length(offset(point, center, -1)) - .176f * p[DROP_SIZE], .19f);
  }
  return d;
}

static float ellipse(float x, float y, float width, float height) {
  return sqrtf(square(x / width) + square(y / height)) - 1;
}

static Vec face(const Pose *pose, Vec v, Vec color) {
  if (v.z < .30f)
    return color;
  float u = fabsf(v.x), x = u - .285f, y = v.y + .105f;
  float a = .936f * x + .352f * y, b = -.352f * x + .936f * y;
  float eye = MAX(ellipse(a, b, .148, .164), (b - .044f) * 7);
  float lip = v.y + .318f;
  float mouth = MAX(fabsf(lip - .82f * u * u) - .019f, u - .137f);
  float wink = pose->wink;
  switch (pose->look) {
  case JINX:
    if (v.x < 0)
      eye = ellipse(x, y, .13, .178);
    mouth = MAX(fabsf(lip - v.x * .22f - .78f * u * u) - .022f, u - .17f);
    G_GNUC_FALLTHROUGH;
  case IMP:
    if (v.x > 0)
      wink = 0;
    break;
  case PIP:
    eye = ellipse(x, y, .096, .183);
    mouth = ellipse(u, lip, .054, .042);
    break;
  case BRAMBLE:
    eye = MAX(fabsf(b + .02f) - .056f, fabsf(a) - .158f) * 8;
    mouth = MAX(fabsf(lip) - .018f, u - .113f);
    break;
  case DROWSE:
    eye = MAX(ellipse(x, y, .154, .115), (y + .036f) * 9);
    mouth = ellipse(u, lip, .054, .042);
    break;
  case CROWN:
    eye = (fabsf(x) + fabsf(y) * .74f - .129f) * 7;
    break;
  case FIZZ:
  case BITE:
    eye = pose->look == FIZZ ? ellipse(x, y - .044f + 3.9f * x * x, .148, .053)
                             : ellipse(x, y, .112, .115);
    mouth = MAX(ellipse(u, lip, .177, .129) - .30f * pose->expression, lip - .012f);
    break;
  case ROOK:
    eye = MAX(ellipse(x, y, .164, .17), y * 8);
    mouth = MAX(fabsf(lip) - .018f, u - .113f);
    break;
  case PETAL:
    eye = MIN(ellipse(fabsf(x) - .06f, y - .042f, .077, .077),
              MAX(fabsf(x) * .95f - y * .78f - .116f, y - .045f) * 9);
    color = offset(color, (Vec){.11, .16, .14}, pose->expression *
                   expf(-80 * (square(x - .08f) + square(y + .15f))));
    break;
  case DASH:
    eye = MAX(fabsf(b) - .044f, fabsf(a) - .17f) * 9;
    mouth = MAX(fabsf(lip - v.x * .22f - .78f * u * u) - .022f, u - .17f);
    break;
  case ORACLE:
    x = u;
    eye = ellipse(x, y, .28, .201);
    mouth = ellipse(x, y, .098, .098) + .38f * pose->expression + wink * 2;
    break;
  }
  float closed = ellipse(x, y + .015f + 2.7f * x * x, pose->look == ORACLE ? .237 : .145, .036);
  eye += wink * (closed - eye);
  Vec milk = {1, .984, .94};
  if (eye < 0)
    color = offset(milk, (Vec){1, 1, 1}, -.14f * unit(1 + 3 * eye));
  else
    color = offset(color, color, -.30f * unit(1 - 4 * eye));
  if (mouth < 0)
    color = (Vec){.175, .003, .038};
  if ((pose->look == BITE || pose->look == BRAMBLE || (pose->look == IMP && v.x > 0)) &&
      fabsf(u - .085f) - .40f * lip < .04f && fabsf(lip + .037f) < .046f)
    color = milk;
  return color;
}

static unsigned pixel(const Scene *s, Vec p) {
  for (int i = 0; i < 72; i++) {
    float d = distance_to_imp(s, p);
    if (d < .001f)
      break;
    p.z -= .87f * d;
    if (p.z < -1.2f)
      return 0;
  }
  const float e = .002f;
  float d = distance_to_imp(s, p);
  if (d > .004f)
    return 0;
  Vec n = {distance_to_imp(s, (Vec){p.x + e, p.y, p.z}) - d,
           distance_to_imp(s, (Vec){p.x, p.y + e, p.z}) - d,
           distance_to_imp(s, (Vec){p.x, p.y, p.z + e}) - d};
  float norm = length(n);
  if (norm > 0)
    n = (Vec){n.x / norm, n.y / norm, n.z / norm};
  Vec r = offset((Vec){0, 0, -1}, n, 2 * n.z);
  float diffuse = unit(.42f + .56f * (-.496f * n.x + .685f * n.y + .535f * n.z));
  float light = unit(-.496f * r.x + .685f * r.y + .535f * r.z);
  unsigned rgb = models[s->pose->look].color;
  Vec pigment = {(rgb >> 16) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f};
  Vec dark = {pigment.x * .255f, pigment.y * .075f, pigment.z * .345f};
  Vec color = offset(dark, offset(pigment, dark, -1), diffuse);
  color = offset(color, pigment, .34f * unit((-.35f - p.y) / .47f));
  color = offset(color, (Vec){.99, .21, .22}, .74f * square(unit(1 - n.z)));
  color = offset(color, (Vec){1, .76, .74},
                 .20f * powf(light, 6) + .64f * powf(light, 46) + .24f * powf(light, 180));
  color = offset(color, (Vec){.98, .46, .49},
                 .87f * powf(unit(.75f * r.x + .45f * r.y - .49f * r.z), 14));
  color = face(s->pose, local(s, p), color);
  return 0xff000000 | (unsigned)(255 * unit(color.x)) << 16 |
         (unsigned)(255 * unit(color.y)) << 8 | (unsigned)(255 * unit(color.z));
}

static cairo_surface_t *render(const Pose *pose, int size) {
  Scene s = scene(pose);
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
  unsigned *pixels = (unsigned *)cairo_image_surface_get_data(surface);
  float step = (2.26f + .21f * pose->position[DROP_SIZE]) / size;
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      Vec p = {(x + .5f - size / 2) * step, (size / 2 - y - .5f) * step, 1.28};
      pixels[y * size + x] = pixel(&s, p);
    }
  cairo_surface_mark_dirty(surface);
  return surface;
}

typedef struct {
  Pose pose;
  int size;
  float velocity[AXES], target[AXES];
  gint64 last, reaction;
  guint tick;
  gboolean grabbed, dragging, hovering;
} Portrait;

static const float resting[AXES] = {[YAW] = .21f};

static float pulse(float ms, int delay, int duration) {
  return square(sinf(G_PI * unit((ms - delay) / duration)));
}

static void react(Pose *goal, float ms) {
  float *p = goal->position;
  float beat = pulse(ms, 0, 520), slow = pulse(ms, 0, 980), quick = pulse(ms, 0, 300);
  float wave = sinf(ms * .025f) * beat;
  goal->expression = slow + .3f * beat;
  switch (goal->look) {
  case IMP:
    p[STRETCH] -= .085f * beat;
    p[LEAN] += .09f * beat;
    p[YAW] += .12f * beat;
    p[PITCH] -= .17f * beat;
    goal->wink = beat;
    break;
  case PIP:
    p[STRETCH] += .13f * beat;
    p[LIFT] += .075f * beat;
    p[PITCH] += .21f * beat;
    goal->wink = pulse(ms, 370, 140);
    break;
  case BRAMBLE:
    p[STRETCH] -= .045f * beat;
    p[LEAN] += .1f * wave;
    p[YAW] += .32f * wave;
    break;
  case DROWSE:
    p[STRETCH] -= .12f * slow;
    p[LIFT] -= .055f * slow;
    p[PITCH] -= .35f * slow;
    goal->wink = unit(1.9f * slow);
    break;
  case CROWN:
    p[STRETCH] -= .07f * beat;
    p[LIFT] -= .045f * beat;
    p[PITCH] -= .59f * beat;
    goal->wink = beat;
    break;
  case FIZZ:
    goal->wink = quick + pulse(ms, 325, 315);
    p[STRETCH] += .075f * goal->wink;
    p[LIFT] += .11f * goal->wink;
    p[YAW] += .11f * wave;
    break;
  case ROOK:
    p[YAW] += .75f * sinf(ms * .009f) * slow;
    goal->wink = pulse(ms, 740, 140);
    break;
  case PETAL:
    p[STRETCH] -= .08f * slow;
    p[LEAN] -= .19f * slow;
    p[YAW] -= .44f * slow;
    p[PITCH] -= .12f * slow;
    goal->wink = slow;
    break;
  case DASH:
    p[LEAN] += .24f * wave;
    p[YAW] -= .72f * quick;
    goal->wink = pulse(ms, 20, 120);
    break;
  case ORACLE:
    p[STRETCH] += .083f * slow;
    p[LIFT] += .09f * slow;
    goal->wink = pulse(ms, 740, 170);
    break;
  case BITE:
    goal->wink = pulse(ms, 275, 170);
    p[STRETCH] += .09f * quick - .17f * pulse(ms, 265, 220);
    p[PITCH] += .26f * quick - .23f * pulse(ms, 265, 220);
    break;
  case JINX:
    p[LEAN] += .27f * sinf(ms * .014f) * slow;
    p[YAW] += .17f * slow;
    p[PITCH] -= .09f * slow;
    goal->wink = beat;
    break;
  }
}

static gboolean advance(Portrait *p, gint64 now) {
  const Model *model = &models[p->pose.look];
  Pose goal = {.look = p->pose.look};
  memcpy(goal.position, p->target, sizeof(p->target));
  float ms = (now - p->reaction) / 1000.f;
  gboolean moving = p->reaction && ms < 1000;
  if (moving)
    react(&goal, MAX(0, ms));
  p->pose.wink = goal.wink;
  p->pose.expression = goal.expression;
  float *x = p->pose.position, *v = p->velocity;
  float dt = CLAMP((now - p->last) / 1000000.f, 0, .067f);
  p->last = now;
  while (dt > 0) {
    float h = MIN(dt, 1.f / 144);
    for (int i = 0; i < AXES; i++) {
      float frequency = model->frequency, damping = model->damping;
      if (i == SWAY) {
        frequency *= .74f;
        damping = 4.8f;
        goal.position[i] = CLAMP(-.064f * v[LEAN] + .018f * v[YAW], -.2f, .2f);
      } else if (i >= YAW) {
        frequency = i >= DROP_X ? 24 : 21;
        damping = i >= DROP_X ? 15 : 16;
      }
      v[i] += ((goal.position[i] - x[i]) * square(frequency) - 2 * damping * v[i]) * h;
      x[i] += v[i] * h;
    }
    dt -= h;
  }
  x[STRETCH] = CLAMP(x[STRETCH], -.18f, .175f);
  x[LEAN] = CLAMP(x[LEAN], -.275f, .275f);
  for (int i = 0; i < AXES; i++)
    if (fabsf(x[i] - goal.position[i]) > .001f || fabsf(v[i]) > .012f)
      moving = TRUE;
  return moving;
}

static gboolean animations(GtkWidget *w) {
  gboolean enabled;
  g_object_get(gtk_widget_get_settings(w), "gtk-enable-animations", &enabled, NULL);
  return enabled;
}

static void reset(Portrait *p) {
  *p = (Portrait){.size = p->size, .pose.look = p->pose.look};
  memcpy(p->target, resting, sizeof(resting));
  memcpy(p->pose.position, resting, sizeof(resting));
}

static gboolean tick(GtkWidget *w, GdkFrameClock *clock, gpointer data) {
  Portrait *p = data;
  gtk_widget_queue_draw(w);
  if (!animations(w))
    reset(p);
  else if (advance(p, gdk_frame_clock_get_frame_time(clock)))
    return G_SOURCE_CONTINUE;
  p->tick = 0;
  memcpy(p->pose.position, p->target, sizeof(p->target));
  memset(p->velocity, 0, sizeof(p->velocity));
  return G_SOURCE_REMOVE;
}

static void animate(GtkWidget *w, Portrait *p) {
  if (!p->tick) {
    p->last = g_get_monotonic_time();
    p->tick = gtk_widget_add_tick_callback(w, tick, p, NULL);
  }
}

static void stop(GtkWidget *w, Portrait *p) {
  if (p->tick)
    gtk_widget_remove_tick_callback(w, p->tick);
  reset(p);
}

static gboolean hit(GtkWidget *owner, GtkWidget *w, double x, double y, float *dx, float *dy) {
  int left, top;
  if (!gtk_widget_get_mapped(w) || !gtk_widget_get_opacity(w) ||
      !gtk_widget_translate_coordinates(w, owner, 0, 0, &left, &top))
    return FALSE;
  *dx = (x - left) / gtk_widget_get_allocated_width(w) - .5f;
  *dy = (y - top) / gtk_widget_get_allocated_height(w) - .5f;
  return fabsf(*dx) <= .5f && fabsf(*dy) <= .5f;
}

static void release_pose(GtkWidget *w, Portrait *p) {
  p->hovering = p->grabbed = p->dragging = FALSE;
  memcpy(p->target, resting, sizeof(resting));
  animate(w, p);
}

static gboolean follow(GtkWidget *owner, GdkEvent *event, GtkWidget *w) {
  Portrait *p = g_object_get_data(G_OBJECT(w), "imp");
  if (p->grabbed)
    return FALSE;
  if (!animations(w)) {
    if (p->hovering) {
      stop(w, p);
      gtk_widget_queue_draw(w);
    }
    return FALSE;
  }
  float x, y;
  if (event->type == GDK_MOTION_NOTIFY && hit(owner, w, event->motion.x, event->motion.y, &x, &y)) {
    if (!p->hovering)
      p->reaction = g_get_monotonic_time();
    p->hovering = TRUE;
    p->target[YAW] = 1.28f * x;
    p->target[PITCH] = -.77f * y;
    animate(w, p);
  } else if (p->hovering)
    release_pose(w, p);
  return FALSE;
}

static void begin(GtkGestureDrag *drag, double x, double y, GtkWidget *w) {
  Portrait *p = g_object_get_data(G_OBJECT(w), "imp");
  GtkWidget *owner = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(drag));
  float dx, dy;
  if (animations(w) && hit(owner, w, x, y, &dx, &dy)) {
    p->grabbed = TRUE;
    p->reaction = g_get_monotonic_time();
    p->velocity[STRETCH] -= 1.4f;
    animate(w, p);
  }
}

static void stretch(Portrait *p, float x, float y) {
  float distance = hypotf(x, y), reach = distance > .02f ? MIN(.926f / distance, 3.5f) : 0;
  p->target[DROP_X] = x * reach;
  p->target[DROP_Y] = -y * reach;
  p->target[DROP_SIZE] = unit(distance * 5);
  p->target[STRETCH] = CLAMP(-y * .72f, -.15f, .15f);
  p->target[LEAN] = CLAMP(x * 1.2f, -.23f, .23f);
  p->target[LIFT] = CLAMP(-y * .19f, -.038f, .038f);
  p->target[YAW] = CLAMP(x * 3, -2 * G_PI, 2 * G_PI);
  p->target[PITCH] = CLAMP(-y * 1.8f, -.55f, .55f);
}

static void pull(GtkGestureDrag *drag, double dx, double dy, GtkWidget *w) {
  Portrait *p = g_object_get_data(G_OBJECT(w), "imp");
  if (!p->grabbed)
    return;
  if (!p->dragging) {
    if (!gtk_drag_check_threshold(w, 0, 0, dx, dy))
      return;
    gtk_gesture_set_state(GTK_GESTURE(drag), GTK_EVENT_SEQUENCE_CLAIMED);
    p->reaction = 0;
    p->dragging = TRUE;
  }
  stretch(p, dx / p->size, dy / p->size);
  animate(w, p);
}

static void end(GtkGestureDrag *drag, double dx, double dy, GtkWidget *w) {
  Portrait *p = g_object_get_data(G_OBJECT(w), "imp");
  if (p->grabbed)
    release_pose(w, p);
}

static void cancel(GtkGesture *gesture, GdkEventSequence *sequence, GtkWidget *w) {
  Portrait *p = g_object_get_data(G_OBJECT(w), "imp");
  if (p->grabbed)
    release_pose(w, p);
}

static void bind_input(GtkWidget *w, Portrait *p) {
  if (g_object_get_data(G_OBJECT(w), "imp-drag"))
    return;
  GtkWidget *owner = gtk_widget_get_ancestor(w, GTK_TYPE_BUTTON);
  if (!owner)
    owner = w;
  gtk_widget_add_events(owner, GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
  g_signal_connect_object(owner, "motion-notify-event", G_CALLBACK(follow), w, 0);
  g_signal_connect_object(owner, "leave-notify-event", G_CALLBACK(follow), w, 0);
  GtkGesture *drag = gtk_gesture_drag_new(owner);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drag), GTK_PHASE_CAPTURE);
  g_signal_connect(drag, "drag-begin", G_CALLBACK(begin), w);
  g_signal_connect(drag, "drag-update", G_CALLBACK(pull), w);
  g_signal_connect(drag, "drag-end", G_CALLBACK(end), w);
  g_signal_connect(drag, "cancel", G_CALLBACK(cancel), w);
  g_object_set_data_full(G_OBJECT(w), "imp-drag", drag, g_object_unref);
}

static gboolean draw(GtkWidget *w, cairo_t *cr, Portrait *portrait) {
  static cairo_surface_t *rest[JINX + 1];
  enum Imp look = portrait->pose.look;
  if (!look)
    return FALSE;
  gboolean active = portrait->tick || portrait->hovering || portrait->dragging;
  if (!active && !rest[look])
    rest[look] = render(&portrait->pose, 96);
  cairo_surface_t *surface = active ? render(&portrait->pose, portrait->size * 2) : rest[look];
  float scale = (float)portrait->size / cairo_image_surface_get_width(surface);
  cairo_scale(cr, scale, scale);
  cairo_set_source_surface(cr, surface, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
  cairo_paint(cr);
  if (active)
    cairo_surface_destroy(surface);
  return FALSE;
}

GtkWidget *imp_new(int size) {
  GtkWidget *w = gtk_drawing_area_new();
  Portrait *portrait = g_new0(Portrait, 1);
  portrait->size = size;
  g_object_set_data_full(G_OBJECT(w), "imp", portrait, g_free);
  gtk_widget_set_size_request(w, size, size);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  gtk_widget_set_halign(w, GTK_ALIGN_CENTER);
  g_signal_connect(w, "draw", G_CALLBACK(draw), portrait);
  g_signal_connect(w, "map", G_CALLBACK(bind_input), portrait);
  g_signal_connect(w, "unmap", G_CALLBACK(stop), portrait);
  return w;
}

void set_look(GtkWidget *w, enum Imp look) {
  Portrait *portrait = g_object_get_data(G_OBJECT(w), "imp");
  if (portrait->pose.look == look)
    return;
  stop(w, portrait);
  portrait->pose.look = look;
  gtk_widget_queue_draw(w);
}
