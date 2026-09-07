// The one and only C++ translation unit in APSIS. See b2c.h for why.

#include "phys/b2c.h"

#include <new>

#include <box2d/box2d.h>

// The handles are never dereferenced on the C side, so casting straight across is
// safe and costs nothing. No wrapper struct, no allocation, no bookkeeping.
static inline b2World       *W(b2cWorld *w)             { return reinterpret_cast<b2World *>(w); }
static inline const b2World *W(const b2cWorld *w)       { return reinterpret_cast<const b2World *>(w); }
static inline b2Body        *B(b2cBody *b)              { return reinterpret_cast<b2Body *>(b); }
static inline const b2Body  *B(const b2cBody *b)        { return reinterpret_cast<const b2Body *>(b); }

extern "C" {

b2cWorld *b2cWorldCreate(float gravityX, float gravityY)
{
	// P24, wave 7. NON-THROWING ALLOCATION. Plain `new` throws std::bad_alloc on failure, and
	// every caller of this function is C, built with no exception model at all — every one of
	// them is `extern "C"`, and an exception unwinding out of an extern "C" boundary is
	// undefined behaviour, which on devkitARM is almost certainly a hard abort with no
	// diagnostic. `std::nothrow` turns allocation failure into an ordinary NULL return, which
	// is a value both callers in craftbody.c already handle: craftBodyInit and craftBodySplit
	// each check `!cb->world` / `!dst->world` and return false rather than touch it. On a
	// console with 64 MB of FCRAM shared with the whole system, and every stage separation,
	// docking split and free-placed island allocating a fresh b2World, this is not a
	// hypothetical worth leaving unhandled.
	b2World *w = new (std::nothrow) b2World(b2Vec2(gravityX, gravityY));
	return reinterpret_cast<b2cWorld *>(w);
}

void b2cWorldDestroy(b2cWorld *world)
{
	delete W(world);
}

void b2cWorldStep(b2cWorld *world, float dt, int velIters, int posIters)
{
	W(world)->Step(dt, velIters, posIters);
}

int b2cWorldBodyCount(const b2cWorld *world)
{
	return W(world)->GetBodyCount();
}

b2cBody *b2cAddStaticEdge(b2cWorld *world, float x1, float y1, float x2, float y2)
{
	b2BodyDef def;                     // defaults to b2_staticBody
	b2Body *body = W(world)->CreateBody(&def);

	b2EdgeShape edge;
	edge.SetTwoSided(b2Vec2(x1, y1), b2Vec2(x2, y2));
	body->CreateFixture(&edge, 0.0f);  // density is ignored on static bodies

	return reinterpret_cast<b2cBody *>(body);
}

b2cBody *b2cAddDynamicBox(b2cWorld *world, float x, float y,
                          float halfW, float halfH, float density)
{
	b2BodyDef def;
	def.type = b2_dynamicBody;
	def.position.Set(x, y);
	b2Body *body = W(world)->CreateBody(&def);

	b2PolygonShape box;
	box.SetAsBox(halfW, halfH);

	b2FixtureDef fix;
	fix.shape    = &box;
	fix.density  = density;
	fix.friction = 0.3f;
	body->CreateFixture(&fix);

	return reinterpret_cast<b2cBody *>(body);
}

void b2cBodyDestroy(b2cWorld *world, b2cBody *body)
{
	W(world)->DestroyBody(B(body));
}

void b2cBodyGetTransform(const b2cBody *body, float *x, float *y, float *angleRad)
{
	const b2Transform &t = B(body)->GetTransform();
	if (x)        *x        = t.p.x;
	if (y)        *y        = t.p.y;
	if (angleRad) *angleRad = B(body)->GetAngle();
}

bool b2cBodyAwake(const b2cBody *body)
{
	return B(body)->IsAwake();
}

// ---------------------------------------------------------------------------
// Phase 4.3 additions.
// ---------------------------------------------------------------------------

b2cBody *b2cAddDynamicBody(b2cWorld *world, float x, float y, float angleRad)
{
	b2BodyDef def;
	def.type = b2_dynamicBody;
	def.position.Set(x, y);
	def.angle = angleRad;

	// C15. Explicit rather than relying on the default, because "landed and idle craft
	// leave the solver" is a performance claim the culling ledger makes and a reader
	// should be able to find where it is turned on.
	def.allowSleep = true;

	return reinterpret_cast<b2cBody *>(W(world)->CreateBody(&def));
}

bool b2cBodyAddPolygon(b2cBody *body, const float *xy, int n,
                       float density, float friction, float restitution)
{
	if (n < 3 || n > b2_maxPolygonVertices)
		return false;

	b2Vec2 pts[b2_maxPolygonVertices];
	for (int i = 0; i < n; i++)
		pts[i].Set(xy[i * 2], xy[i * 2 + 1]);

	b2PolygonShape poly;
	poly.Set(pts, n);

	// b2PolygonShape::Set welds nearly-coincident and collinear points without saying
	// so. If the count came back different, the shape Box2D will simulate is not the
	// hull in data/parts.txt, and the caller needs to know that rather than find out
	// later from a collision that misses.
	if (poly.m_count != n)
		return false;

	b2FixtureDef fix;
	fix.shape       = &poly;
	fix.density     = density;
	fix.friction    = friction;
	fix.restitution = restitution;
	B(body)->CreateFixture(&fix);
	return true;
}

void b2cBodyGetMassData(const b2cBody *body, float *mass,
                        float *comX, float *comY, float *inertia)
{
	b2MassData md;
	B(body)->GetMassData(&md);
	if (mass)    *mass    = md.mass;
	if (comX)    *comX    = md.center.x;
	if (comY)    *comY    = md.center.y;
	// b2MassData::I is about the ORIGIN; the parallel-axis term is subtracted so this
	// returns the inertia about the centre of mass, which is the one that governs how
	// the craft actually rotates and the one every textbook figure is quoted as.
	if (inertia) *inertia = md.I - md.mass * b2Dot(md.center, md.center);
}

b2cBody *b2cAddStaticChain(b2cWorld *world, const float *xy, int n)
{
	// The chain is built on the stack rather than allocated: the terrain window under a
	// craft is bounded by design (C17), and a heap allocation per rebuild would be a
	// per-frame malloc in the one place that must not have one. Over the limit is a
	// refusal, not a truncation — a silently shortened chain is a hole in the ground.
	static const int MAX = B2C_CHAIN_MAX;
	if (n < 2 || n > MAX)
		return nullptr;

	b2BodyDef def;   // defaults to b2_staticBody at the origin
	b2Body *body = W(world)->CreateBody(&def);

	b2Vec2 pts[MAX];
	for (int i = 0; i < n; i++)
		pts[i].Set(xy[i * 2], xy[i * 2 + 1]);

	// Ghost vertices, EXTRAPOLATED past each end rather than repeating the endpoints.
	// They tell Box2D which way the ground continues outside the window, which is what
	// stops a craft sliding along it from catching on the chain's ends — the same
	// interior-vertex problem b2ChainShape exists to solve, at the boundary. Repeating
	// an endpoint would make a zero-length ghost segment and give Box2D no direction.
	const b2Vec2 prev = 2.0f * pts[0]     - pts[1];
	const b2Vec2 next = 2.0f * pts[n - 1] - pts[n - 2];

	b2ChainShape chain;
	chain.CreateChain(pts, n, prev, next);
	body->CreateFixture(&chain, 0.0f);

	return reinterpret_cast<b2cBody *>(body);
}

void b2cBodySetSleepingAllowed(b2cBody *body, bool allowed)
{
	B(body)->SetSleepingAllowed(allowed);
}

void b2cBodyGetVelocity(const b2cBody *body, float *vx, float *vy, float *angularRad)
{
	const b2Vec2 v = B(body)->GetLinearVelocity();
	if (vx)         *vx         = v.x;
	if (vy)         *vy         = v.y;
	if (angularRad) *angularRad = B(body)->GetAngularVelocity();
}

void b2cBodySetVelocity(b2cBody *body, float vx, float vy, float angularRad)
{
	B(body)->SetLinearVelocity(b2Vec2(vx, vy));
	B(body)->SetAngularVelocity(angularRad);
}

void b2cBodySetTransform(b2cBody *body, float x, float y, float angleRad)
{
	B(body)->SetTransform(b2Vec2(x, y), angleRad);
}

void b2cBodySetMassData(b2cBody *body, float mass, float comX, float comY, float inertia)
{
	b2MassData md;
	md.mass   = mass;
	md.center.Set(comX, comY);

	// b2MassData::I is about the BODY ORIGIN; the caller's is about the centre of mass. The
	// shift out is the parallel-axis theorem, and b2Body::SetMassData immediately shifts it
	// back in. Doing it here keeps every caller on one convention — the same one
	// b2cBodyGetMassData reports, so a value read back matches the value set.
	md.I = inertia + mass * (comX * comX + comY * comY);

	B(body)->SetMassData(&md);
}

void b2cBodyApplyForceLocal(b2cBody *body, float fx, float fy,
                            float px, float py, bool wake)
{
	b2Body *b = B(body);
	// GetWorldVector rotates without translating (a direction); GetWorldPoint rotates AND
	// translates (a position). Using the wrong one of the pair is the classic version of
	// this bug: thrust that points correctly but is applied at the world origin, which
	// gives the rocket an enormous phantom torque about the planet's centre.
	const b2Vec2 f = b->GetWorldVector(b2Vec2(fx, fy));
	const b2Vec2 p = b->GetWorldPoint(b2Vec2(px, py));
	b->ApplyForce(f, p, wake);
}

void b2cBodyApplyForceToCentre(b2cBody *body, float fx, float fy, bool wake)
{
	B(body)->ApplyForceToCenter(b2Vec2(fx, fy), wake);
}

void b2cBodySetBullet(b2cBody *body, bool bullet)
{
	B(body)->SetBullet(bullet);
}

} // extern "C"
