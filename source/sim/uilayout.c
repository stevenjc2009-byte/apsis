#include "uilayout.h"

#include <math.h>

// One cell plus the gap that follows it. Every position in here is a multiple of this, and
// writing it once is what makes the hit test and the rect emitter provably the same
// arithmetic rather than two expressions that look alike.
static float pitchX(const UiPaletteLayout *L) { return L->cell_w + L->gap; }
static float pitchY(const UiPaletteLayout *L) { return L->cell_h + L->gap; }

bool uiRectContains(const UiRect *r, float px, float py)
{
	return px >= r->x && px < r->x + r->w && py >= r->y && py < r->y + r->h;
}

int uiPaletteCols(const UiPaletteLayout *L)
{
	// P24, wave 7: every comparison here used to be `<=`/`<`, which is false for a NaN
	// operand exactly like every other IEEE-754 comparison — so a NaN w, h, cell_w or
	// cell_h fell through this guard and reached `(int)floorf(usable / pitchX(L))` below,
	// where converting a NaN float to int is undefined behaviour on ARM rather than the "0
	// columns" answer every other degenerate layout gets. `gap` keeps its `>= 0` shape (a
	// zero gap is legitimate) but is flipped the same way, so a NaN gap is still rejected.
	if (!L || !(L->w > 0.0f) || !(L->h > 0.0f) || !(L->cell_w > 0.0f) ||
	    !(L->cell_h > 0.0f) || !(L->gap >= 0.0f)) {
		return 0;
	}

	// A gap-wide margin on the left, then `cols` cells each followed by a gap — the last
	// cell's trailing gap being the right margin. So the widest arrangement that fits is
	// the one where cols * pitch <= w - gap, and the leading margin is the `- gap`.
	const float usable = L->w - L->gap;
	if (usable < L->cell_w) return 0;

	const int cols = (int)floorf(usable / pitchX(L));
	return cols < 1 ? 1 : cols;
}

int uiPaletteRows(const UiPaletteLayout *L, int n)
{
	const int cols = uiPaletteCols(L);
	if (cols == 0 || n <= 0) return 0;
	return (n + cols - 1) / cols;
}

float uiPaletteContentH(const UiPaletteLayout *L, int n)
{
	const int rows = uiPaletteRows(L, n);
	if (rows == 0) return 0.0f;

	// Margin, then every row with its trailing gap. The last row's trailing gap is the
	// bottom margin, which is why this is rows * pitch and not rows * pitch - gap: a list
	// scrolled to the end should show a margin under the final row, not have it flush
	// against the edge of the panel.
	return L->gap + (float)rows * pitchY(L);
}

float uiPaletteScrollMax(const UiPaletteLayout *L, int n)
{
	if (!L) return 0.0f;
	const float over = uiPaletteContentH(L, n) - L->h;
	return over > 0.0f ? over : 0.0f;
}

float uiPaletteScrollClamp(const UiPaletteLayout *L, int n, float scroll)
{
	const float max = uiPaletteScrollMax(L, n);

	// P24, wave 7 sweep: the same family this file was already fixed for in uiPaletteCols,
	// just shaped as a clamp instead of an early-out, which is why the first pass missed it.
	// `scroll < 0.0f` is false for a NaN scroll just like every other IEEE-754 comparison, so
	// a NaN used to fall through to `scroll > max ? max : scroll` below — also false for NaN
	// — and come back out UNCLAMPED. This function's own header says callers hand it "their
	// raw drag delta", i.e. this is the one place in the module documented to see genuinely
	// untrusted input. A NaN that escaped here would reach uiPaletteVisible's
	// `(int)floorf((scroll - L->gap) / pitchY(L))` and uiPaletteHit's
	// `(int)floorf(ly / pitchY(L))` (ly folds `scroll` in directly) — the exact "NaN cast to
	// int is UB, and a garbage POSITIVE result sails past a `< 0` check" shape already fixed
	// at the top of uiPaletteCols, just one hop further downstream, and in uiPaletteHit's
	// case landing on `row * cols + col` — an index into whatever tile/part list the caller
	// is drawing.
	//
	// NOT REACHABLE TODAY: scene/editor.c is the only caller (its `s_scroll`), and every
	// write to `s_scroll` is either the literal 0.0f or the output of THIS function or of
	// finite, constant-derived rect arithmetic (source/scene/editor.c gridReveal) — nothing
	// in the tree yet feeds it a raw touch delta. Fixed anyway because the header explicitly
	// promises the raw-delta usage that would make it reachable, and closing it here is what
	// protects uiPaletteItemRect, uiPaletteHit and uiPaletteVisible without touching any of
	// them — one place, per this file's own "written twice, they will disagree" reasoning.
	//
	// Chose SILENTLY CLAMP TO ZERO for a NaN scroll — the same outcome a negative one already
	// gets — over propagating it, matching every other degenerate-input answer in this file.
	if (!(scroll > 0.0f)) return 0.0f;   // rejects NaN and non-positive alike; 0 is legitimate
	return scroll > max ? max : scroll;
}

bool uiPaletteItemRect(const UiPaletteLayout *L, int n, int i, float scroll, UiRect *out)
{
	const int cols = uiPaletteCols(L);
	if (cols == 0 || i < 0 || i >= n || !out) return false;

	const int col = i % cols;
	const int row = i / cols;

	out->x = L->x + L->gap + (float)col * pitchX(L);
	out->y = L->y + L->gap + (float)row * pitchY(L) - scroll;
	out->w = L->cell_w;
	out->h = L->cell_h;
	return true;
}

int uiPaletteHit(const UiPaletteLayout *L, int n, float scroll, float px, float py)
{
	const int cols = uiPaletteCols(L);
	if (cols == 0 || n <= 0) return -1;

	// The panel first, and not as an optimisation. Without it a tap below the palette —
	// on whatever the editor puts under it — divides down to a row that exists and would
	// select a part the player cannot even see.
	const UiRect panel = { L->x, L->y, L->w, L->h };
	if (!uiRectContains(&panel, px, py)) return -1;

	const float lx = px - (L->x + L->gap);
	const float ly = py - (L->y + L->gap) + scroll;
	if (lx < 0.0f || ly < 0.0f) return -1;   // inside the panel but in its margin

	const int col = (int)floorf(lx / pitchX(L));
	const int row = (int)floorf(ly / pitchY(L));
	if (col < 0 || col >= cols || row < 0) return -1;

	const int i = row * cols + col;
	if (i < 0 || i >= n) return -1;

	// The division above says which cell's PITCH the point fell in, which includes that
	// cell's trailing gap. Re-deriving the rect and testing it is what turns that into
	// which cell the point fell in — and it is the same call the draw pass makes, so the
	// two cannot drift apart.
	UiRect r;
	if (!uiPaletteItemRect(L, n, i, scroll, &r)) return -1;
	return uiRectContains(&r, px, py) ? i : -1;
}

int uiPaletteVisible(const UiPaletteLayout *L, int n, float scroll, int *first, int *last)
{
	if (first) *first = 0;
	if (last)  *last  = 0;

	const int cols = uiPaletteCols(L);
	const int rows = uiPaletteRows(L, n);
	if (rows == 0) return 0;

	// A row is on screen when any part of it is: its top is above the panel's bottom edge
	// and its bottom is below the panel's top edge. Both bounds are found by dividing and
	// then walking, rather than by a ceil() — the walk is at most a step or two, and it
	// tests the SAME predicate the drawing will, so a row can never be culled and drawn
	// or drawn and culled by a floating-point hair.
	int r0 = (int)floorf((scroll - L->gap) / pitchY(L));
	if (r0 < 0) r0 = 0;
	while (r0 > 0 && L->gap + (float)(r0 - 1) * pitchY(L) + L->cell_h > scroll) r0--;
	while (r0 < rows && L->gap + (float)r0 * pitchY(L) + L->cell_h <= scroll) r0++;
	if (r0 >= rows) return 0;

	int r1 = r0;   // one past the last visible row
	while (r1 < rows && L->gap + (float)r1 * pitchY(L) - scroll < L->h) r1++;
	if (r1 <= r0) return 0;

	int i0 = r0 * cols;
	int i1 = r1 * cols;
	if (i1 > n) i1 = n;
	if (i0 >= i1) return 0;

	if (first) *first = i0;
	if (last)  *last  = i1;
	return i1 - i0;
}
