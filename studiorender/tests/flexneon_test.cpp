// Host test for studiorender/flexneon.h: the NEON flex kernels against the
// scalar code they replace (R_StudioFlexVerts' accumulation, and
// _VectorNormalize as RenormalizeFlexVertices uses it). Builds on any NEON
// host, e.g. an arm64 Mac:
//   c++ -O2 -std=c++11 -I studiorender studiorender/tests/flexneon_test.cpp -o /tmp/flexneon_test && /tmp/flexneon_test
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <float.h>
#include "flexneon.h"

struct Vert { float pos[3]; float norm[3]; float pad[2]; float tan[4]; };

static float Rand( float lo, float hi ) { return lo + ( hi - lo ) * ( rand() / (float)RAND_MAX ); }

static void ScalarAccumulate( Vert &v, const short *d, float scale, float w, bool bTan )
{
	for ( int k = 0; k < 3; k++ )
	{
		v.pos[k] += ( d[k] * scale ) * w;
		v.norm[k] += ( d[3 + k] * scale ) * w;
		if ( bTan )
			v.tan[k] += ( d[3 + k] * scale ) * w;
	}
}

static void ScalarNormalize( float *p )
{
	float r = sqrtf( p[0] * p[0] + p[1] * p[1] + p[2] * p[2] );
	float ir = 1.f / ( r + FLT_EPSILON );
	p[0] *= ir; p[1] *= ir; p[2] *= ir;
}

static double s_flWorstAcc, s_flWorstNorm;
static int s_nFail;

static void Check( const char *what, float a, float b, float tolRel, float tolAbs, double *pWorst )
{
	double diff = fabs( (double)a - b );
	double rel = diff / ( fabs( (double)b ) + 1e-30 );
	if ( diff > tolAbs && rel > *pWorst )
		*pWorst = rel;
	if ( diff > tolAbs && rel > tolRel )
	{
		if ( s_nFail++ < 10 )
			printf( "FAIL %s: neon %.9g scalar %.9g (rel %.3g)\n", what, a, b, rel );
	}
}

int main()
{
	srand( 1 );
	for ( int it = 0; it < 2000000; it++ )
	{
		Vert a, b;
		for ( int k = 0; k < 3; k++ ) { a.pos[k] = Rand( -100, 100 ); a.norm[k] = Rand( -1, 1 ); a.tan[k] = Rand( -1, 1 ); }
		a.tan[3] = ( it & 1 ) ? 1.0f : -1.0f;
		a.pad[0] = 12345.0f; a.pad[1] = -5.0f;
		b = a;
		short d[8];
		for ( int k = 0; k < 6; k++ ) d[k] = (short)( rand() % 65536 - 32768 );
		d[6] = d[7] = 0x7fff;	// never read as data
		float scale = Rand( 1e-5f, 1e-3f ), w = Rand( -1, 1 );
		bool bTan = ( it % 3 ) != 0;
		ScalarAccumulate( b, d, scale, w, bTan );
		FlexAccumulateNeon( a.pos, bTan ? a.tan : NULL, d, scale * w );
		for ( int k = 0; k < 3; k++ )
		{
			Check( "pos", a.pos[k], b.pos[k], 2e-6f, 1e-5f, &s_flWorstAcc );
			Check( "norm", a.norm[k], b.norm[k], 2e-6f, 1e-6f, &s_flWorstAcc );
			Check( "tan", a.tan[k], b.tan[k], 2e-6f, 1e-6f, &s_flWorstAcc );
		}
		if ( a.tan[3] != b.tan[3] || a.pad[0] != 12345.0f || a.pad[1] != -5.0f )
		{
			if ( s_nFail++ < 10 ) printf( "FAIL: wrote outside xyz\n" );
		}

		// renormalize: lengths from 0 and tiny to large
		float mag = ( it % 50 == 0 ) ? 0.0f : powf( 10.0f, Rand( -6, 3 ) );
		for ( int k = 0; k < 3; k++ ) { a.norm[k] = Rand( -1, 1 ) * mag; a.tan[k] = Rand( -1, 1 ) * mag; }
		b = a;
		ScalarNormalize( b.norm );
		if ( bTan ) ScalarNormalize( b.tan );
		FlexRenormalizeNeon( a.norm, bTan ? a.tan : NULL );
		for ( int k = 0; k < 3; k++ )
		{
			Check( "nnorm", a.norm[k], b.norm[k], 2e-6f, 1e-7f, &s_flWorstNorm );
			Check( "ntan", a.tan[k], b.tan[k], 2e-6f, 1e-7f, &s_flWorstNorm );
		}
		if ( a.tan[3] != b.tan[3] || a.pad[0] != 12345.0f )
		{
			if ( s_nFail++ < 10 ) printf( "FAIL: renormalize wrote outside xyz\n" );
		}
	}
	printf( "accumulate worst relative difference %.3g, renormalize %.3g; %d failures\n", s_flWorstAcc, s_flWorstNorm, s_nFail );
	return s_nFail ? 1 : 0;
}
