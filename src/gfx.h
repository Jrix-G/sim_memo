/* Mini bibliotheque graphique : fenetre X11 + dessin logiciel. */
#ifndef GFX_H
#define GFX_H
#include <stdint.h>
typedef uint32_t Color;   /* 0xRRGGBB */
typedef struct { int x, y, w, h; } Rect;
enum { PETIT, MOYEN, GRAND };
enum { IN_QUIT = 1, IN_KEY, IN_CLICK, IN_WHEEL, IN_REDRAW };
typedef struct { int type, key, x, y, delta; } Input;   /* key : KeySym X11 */

extern int gfx_w, gfx_h, mouse_x, mouse_y;
int   gfx_open(const char *title, int w, int h);
void  gfx_close(void);
int   gfx_poll(Input *in);
void  gfx_present(void);
void  gfx_clip(Rect r);
void  gfx_noclip(void);
void  fill(int x, int y, int w, int h, Color c);
void  frame(int x, int y, int w, int h, Color c);
int   text(int x, int y, int font, Color c, const char *utf8);   /* rend la largeur */
int   text_w(int font, const char *utf8);
int   font_h(int font);
Color mix(Color a, Color b, float t);
int   inside(Rect r, int x, int y);
#endif
