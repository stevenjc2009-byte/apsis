// APSIS — the trajectory line, turned into vertices. Phase 6.2, the emitting half of C9.
//
// sim/trajectory.c decides WHERE the points go and WHICH segments can be seen. This file
// does the two things that cannot be host-tested because they need citro3d's types: it
// projects world points through the Camera, and it extrudes each surviving segment into
// a quad.
//
// ⚠ THE PICA200 HAS NO LINE PRIMITIVE. This is the fact that shapes the whole file. A
// "200-point trajectory" is 199 quads and 1194 vertices, every one of them alpha
// blended, and Phase 1 measured it as the second-largest vertex producer in the entire
// worst-case scene. There is no cheap way to draw a line here — there is only drawing
// fewer of them, which is what C9 is for.
//
// One consequence worth stating because it is easy to forget when reading the numbers
// below: the cull saves VERTEX and FILL cost, not sampling cost. Every point is still
// sampled (that is one conic evaluation, measured under 0.2 ms for 200 in Phase 2.5);
// what a rejected segment skips is six vertices and its share of the blended fill, which
// is the expensive half on this GPU.

#pragma once

#include "gfx/vertex.h"
#include "sim/camera.h"
#include "sim/trajectory.h"
#include "sim/wvec2.h"

typedef struct {
	// Half the drawn line width, in pixels. 1.5 gives a 3 px line, which is what the
	// Phase 1 spike used and what reads legibly on a 400x240 top screen.
	float half_w;

	// Line colour, 0..1.
	float r, g, b;

	// Alpha at the craft end and at the far end of the sampled span. Interpolating
	// between them fades the line away from the rocket, which is how the player can tell
	// which way round the orbit they are going — a uniform ring cannot show direction.
	float a_head;
	float a_tail;
} TrajStyle;

// Vertices per emitted segment: two triangles.
#define TRAJ_VERTS_PER_SEG 6

// Projects `pts` (planet-frame world positions, as produced by trajSample) through
// `cam`, drops every segment that cannot put a fragment on screen, and writes
// TRAJ_VERTS_PER_SEG vertices for each survivor.
//
// Returns the number of vertices written. `*culled`, if given, receives the number of
// segments REJECTED — which is the instrument for C9, because a cull that silently does
// nothing and a cull that is working both draw a correct-looking line. `*emitted`, if
// given, receives the number kept.
//
// Emission stops on a whole segment when `max` would be exceeded, never mid-quad: half a
// quad is a stray triangle across the screen, which is far more alarming than a
// trajectory that stops short.
int trajDrawBuild(const wvec2 *pts, int count, const Camera *cam,
                  int screen_w, int screen_h, const TrajStyle *style,
                  Vertex *out, int max, int *emitted, int *culled);

// ---------------------------------------------------------------------------------
// Markers (P8)
// ---------------------------------------------------------------------------------

// The ring around each marker is an octagon of unit-radius segments — the cheapest
// closed curve that still reads as a circle at ten pixels across, and eight segments
// is where it stops looking like a diamond. Six vertices per segment, like the line.
#define TRAJ_MARKER_SEGS 8
#define TRAJ_MARKER_VERTS (TRAJ_MARKER_SEGS * TRAJ_VERTS_PER_SEG)

// Ring radius, in PIXELS. Screen-sized on purpose: a world-scaled ring would vanish at
// map zoom and swallow the screen at surface zoom, and the marker's whole job is to be
// findable from both.
#define TRAJ_MARKER_RING_PX 4.0f

// One marker's fate on THIS frame, after projection and culling. The pixel positions
// are in the renderer's screen space (origin bottom-left, +y up) and are what the
// label pass anchors to; the `*_on` flags say whether the ring survived the screen
// test, and a label is drawn only when its own flag says so.
typedef struct {
	vec2 ap_px, pe_px, soi_px;
	bool ap_on, pe_on, soi_on;

	// The altitude strings, formatted HERE rather than in the scene so the arithmetic
	// that produces them and the rings they sit beside cannot disagree about rounding.
	// Radius above the primary's surface, kilometres, e.g. "AP 142 KM". A periapsis
	// below the surface reads negative, which is the truth and is SFS's behaviour too.
	//
	// P24: 24 bytes and not 16. "AP " + digits + " KM" leaves NINE digits inside a 16-byte
	// buffer, and nine digits of kilometres runs out just past Neptune's orbit at this
	// scale — a craft on a barely-bound solar orbit is over it, and so is one on a long
	// ellipse out of the Jovian system. snprintf truncates rather than overflows, so the
	// failure was never a crash: the label quietly loses its " KM" and then its last
	// digits, which a player reads as a SMALLER apoapsis rather than as a broken string.
	// A negative periapsis costs a character too. 24 leaves seventeen digits, past the
	// width a double can state exactly.
	char ap_label[24];
	char pe_label[24];

	// Single-character name initial of the body beyond the SOI hand-off, NUL-terminated,
	// or empty when there is no hand-off marker / no body to name.
	char soi_initial[2];
} TrajMarkerScreen;

// Projects `m`'s markers through `cam`, culls each against the screen rect grown by the
// ring radius (the same grown-rectangle idea trajSegmentVisible applies per segment,
// applied per point), and emits TRAJ_MARKER_VERTS vertices per surviving ring into
// `out`. Returns the vertex count written; `*culled`, if given, receives how many of
// the three markers were rejected.
//
// `primary_radius` is the current primary's reference radius in metres — the labels'
// altitudes subtract it. `soi_target` is the initial of the body beyond the hand-off
// boundary as the SCENE derives it (' ' for none): sim/trajectory.c owns WHERE the
// crossing is, the System owns WHO is beyond it, and neither pretends to know the
// other's job.
//
// THE FONT IS NOT TOUCHED HERE. Labels are textDraw's texture and must ride its own
// bind and draw span (gfx/text.h's opening note); this function only fills
// `*scr` so the scene can batch every label into that span itself.
int trajMarkerBuild(const TrajMarkers *m, const Camera *cam,
                    double primary_radius, char soi_target,
                    int screen_w, int screen_h,
                    Vertex *out, int max,
                    TrajMarkerScreen *scr, int *culled);
