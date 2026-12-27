/* Keep geometry and projection independently testable without AppKit. */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct point { float p[4], color[4]; };
struct scene { struct point vertices[24]; uint16_t indices[36]; };

static void geometry(struct scene *s)
{
    /* Duplicate corners per face so every triangle has a solid tint. */
    const float rgb[][3] = {
        {.08,.65,1},{.06,.36,.85},{.35,1,.88},{1,.43,.19},{1,.24,.42},{.6,.28,1}
    };
    const int corners[][2] = {{-1,-1},{1,-1},{1,1},{-1,1}};
    const int triangles[] = {0,1,2,2,3,0};
    for (int f=0; f<6; f++) {
        int axis=f/2;
        for (int i=0; i<4; i++) {
            struct point *v=&s->vertices[4*f+i];
            v->p[axis]=f%2 ? 1 : -1;
            v->p[(axis+1)%3]=corners[i][0];
            v->p[(axis+2)%3]=corners[i][1];
            memcpy(v->color,rgb[f],sizeof rgb[f]);
            v->color[3]=v->p[3]=1;
        }
        for (int i=0; i<6; i++) s->indices[6*f+i]=4*f+triangles[i];
    }
}

static void camera(void *dst, unsigned w, unsigned h, float t)
{
    /* Column-major orthographic rotation. The cube's radius sqrt(3)
       leaves a margin on both axes and fits Vulkan's [0,1] depth. */
    float a=.65f+t, b=.46f+.25f*sinf(t*.74f);
    float c=cosf(a), s=sinf(a), u=cosf(b), v=sinf(b);
    float scale=.5f*(w<h?w:h), x=scale/w, y=scale/h;
    float m[16]={
        x*c, y*v*s, -.25f*u*s, 0,
        0, y*u, .25f*v, 0,
        x*s, -y*v*c, .25f*u*c, 0,
        0, 0, .5f, 1
    };
    memcpy(dst,m,sizeof m);
}

struct options { unsigned w,h; double seconds; const char *capture; unsigned fps,resize,soak; };

/* Keep a regular clock through small sleep overruns. Drop missed deadlines
 * when rendering itself runs late to avoid bursts of catch-up frames. */
static double next_frame(double due, double now, unsigned fps)
{
    return fps ? fmax(due+1.0/fps,now) : now;
}

static int sample_due(double elapsed, double *due)
{
    if (elapsed<*due) return 0;
    *due=(floor(elapsed/10)+1)*10;
    return 1;
}

struct dimensions { unsigned w,h; };
static const struct dimensions script[]={{320,240},{640,480},{384,288},{512,384}};
#define N_RESIZES (sizeof script/sizeof *script)

static int options(struct options *o, int argc, char **argv)
{
    *o=(struct options){.w=640,.h=480,.fps=60};
    for (int i=1;i<argc;i++) {
        if (!strcmp(argv[i],"--soak")) { o->soak=1; continue; }
        if (!strcmp(argv[i],"--resize-test")) { o->resize=1; continue; }
        if (i+1==argc || !argv[i+1][0]) return 0;
        char *s=argv[i+1], *end;
        if (!strcmp(argv[i],"--size")) {
            long w=strtol(s,&end,10);
            if (*end!='x') return 0;
            long h=strtol(end+1,&end,10);
            if (*end || w<1 || h<1 || w>16384 || h>16384) return 0;
            o->w=w; o->h=h;
        } else if (!strcmp(argv[i],"--seconds")) {
            o->seconds=strtod(s,&end);
            if (*end || !(o->seconds>0) || !isfinite(o->seconds)) return 0;
        } else if (!strcmp(argv[i],"--fps")) {
            long fps=strtol(s,&end,10);
            if (*s<'0' || *s>'9' || *end || fps<0 || fps>1000000) return 0;
            o->fps=(unsigned)fps;
        } else if (!strcmp(argv[i],"--capture")) o->capture=s;
        else return 0;
        i++;
    }
    if (!o->seconds) o->seconds=o->soak ? 3600 : 10;
    return 1;
}
