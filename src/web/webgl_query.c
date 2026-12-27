#include "webgl.h"

#define U(k) (w->a[k].u)
#define L(k) (w->a[k].l)

WEB_OP(WebGL2RenderingContextBase, createQuery) {
    GL* gl       = w->self;
    GLQuery* q   = gl_object_new(gl, WI_WebGLQuery, sizeof *q);
    q->h.deleted = gl->lost;
    return q->h.o.self;
}

/**
 * Return where the query of a target is kept; NULL, with an error, for none.
 * @param gl (GL*)
 * @param target (u32)
 * @return (GLQuery**)
 */
static GLQuery** query_slot(GL* gl, u32 target) {
    if (target == GL_ANY_SAMPLES_PASSED || target == GL_ANY_SAMPLES_PASSED_CONSERVATIVE)
        return &gl->queries[0];
    if (target == GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN)
        return &gl->queries[1];
    gl_error(gl, GL_INVALID_ENUM, "invalid target");
    return NULL;
}

/**
 * Note that the result of a query may be asked for: script has gone back to the event loop.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void query_ready(Web* w, JSValue d, void* ud) {
    GLQuery* q = web_unwrap(d, WI_WebGLQuery);
    if (q)
        q->known = true;
}

/**
 * End a query.
 * @param gl (GL*)
 * @param at (GLQuery**)
 * @return (void)
 */
static void end_query(GL* gl, GLQuery** at) {
    GLQuery* q = *at;
    *at        = NULL;
    q->active  = false;
    web_post_task(gl->c.o.w, query_ready, q->h.o.self, NULL, 0);
}

WEB_OP(WebGL2RenderingContextBase, deleteQuery) {
    GL* gl     = w->self;
    GLQuery* q = w->a[0].p;
    if (gl->lost || !q || !gl_usable(gl, q))
        return JS_UNDEFINED;
    for (int i = 0; i < 2; i++)
        if (gl->queries[i] == q)
            gl->queries[i] = NULL;
    q->h.deleted = true;
    gl_free_id(&q->h);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, isQuery) {
    const GLQuery* q = w->a[0].p;
    const GL* gl     = w->self;
    return js_bool(!gl->lost && q && q->h.context == gl->number && q->h.bound && !q->h.deleted);
}

WEB_OP(WebGL2RenderingContextBase, beginQuery) {
    GL_BEGIN(JS_UNDEFINED);
    GLQuery** at = query_slot(gl, U(0));
    GLQuery* q   = w->a[1].p;
    if (!at || !gl_owns(gl, q))
        return JS_UNDEFINED;
    if (*at || q->active || (q->target && q->target != U(0))) {
        gl_error(gl, GL_INVALID_OPERATION, "a query is active, or this one has another target");
        return JS_UNDEFINED;
    }
    q->target  = U(0);
    q->h.bound = true;
    q->active  = true;
    q->known = q->asked = false;
    q->result           = 0;
    *at                 = q;
    if (at == &gl->queries[0]) {
        gl_use(gl);
        if (!q->h.id)
            q->h.id = gpu_new_id(gl->share->gpu);
        gpu_put(gl->share->gpu, GPU_QUERY, &(GpuQuery){.id = q->h.id}, sizeof(GpuQuery), NULL, 0);
    }
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, endQuery) {
    GL_BEGIN(JS_UNDEFINED);
    GLQuery** at = query_slot(gl, U(0));
    if (!at)
        return JS_UNDEFINED;
    if (!*at || (*at)->target != U(0))
        gl_error(gl, GL_INVALID_OPERATION, "no query is active");
    else
        end_query(gl, at);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, getQuery) {
    GL_BEGIN(JS_NULL);
    GLQuery** at = query_slot(gl, U(0));
    if (at && U(1) == GL_CURRENT_QUERY)
        return *at && (*at)->target == U(0) ? (*at)->h.o.self : JS_NULL;
    if (at)
        gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
    return JS_NULL;
}

WEB_OP(WebGL2RenderingContextBase, getQueryParameter) {
    GL_BEGIN(JS_NULL);
    GLQuery* q = w->a[0].p;
    if (!gl_owns(gl, q))
        return JS_NULL;
    if (q->active || !q->h.bound) {
        gl_error(gl, GL_INVALID_OPERATION, "the query is active or was never begun");
        return JS_NULL;
    }
    if (U(1) == GL_QUERY_RESULT_AVAILABLE)
        return js_bool(q->known);
    if (U(1) != GL_QUERY_RESULT) {
        gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
        return JS_NULL;
    }
    if (q->known && !q->asked && q->h.id) {
        u64 seen = 0;
        gl_use(gl);
        gpu_put(gl->share->gpu, GPU_QUERY_READ, &(GpuQuery){.id = q->h.id}, sizeof(GpuQuery), NULL,
                0);
        const u8* got = gl_wait(gl, sizeof seen);
        if (got)
            memcpy(&seen, got, sizeof seen);
        q->result = seen != 0;
        q->asked  = true;
        gl_check_lost();
    }
    return js_number(q->known ? q->result : 0);
}

/**
 * Note that what was drawn before a sync object is done, near enough: a turn of the event loop
 * later.
 * @param w (Web*)
 * @param d (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void sync_ready(Web* w, JSValue d, void* ud) {
    GLSync* s = web_unwrap(d, WI_WebGLSync);
    if (s)
        s->done = true;
}

WEB_OP(WebGL2RenderingContextBase, fenceSync) {
    GL_BEGIN(JS_NULL);
    if (U(0) != GL_SYNC_GPU_COMMANDS_COMPLETE) {
        gl_error(gl, GL_INVALID_ENUM, "invalid condition");
        return JS_NULL;
    }
    if (U(1)) {
        gl_error(gl, GL_INVALID_VALUE, "invalid flags");
        return JS_NULL;
    }
    GLSync* s = gl_object_new(gl, WI_WebGLSync, sizeof *s);
    gpu_flush(gl->share->gpu);
    web_post_task(gl->c.o.w, sync_ready, s->h.o.self, NULL, 0);
    return s->h.o.self;
}

WEB_OP(WebGL2RenderingContextBase, isSync) {
    const GLSync* s = w->a[0].p;
    const GL* gl    = w->self;
    return js_bool(!gl->lost && s && s->h.context == gl->number && !s->h.deleted);
}

WEB_OP(WebGL2RenderingContextBase, deleteSync) {
    GL* gl    = w->self;
    GLSync* s = w->a[0].p;
    if (!gl->lost && s && gl_usable(gl, s))
        s->h.deleted = true;
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, clientWaitSync) {
    GL_BEGIN(js_number(GL_WAIT_FAILED));
    const GLSync* s = w->a[0].p;
    if (!gl_owns(gl, s))
        return js_number(GL_WAIT_FAILED);
    if (U(1) & ~(u32)GL_SYNC_FLUSH_COMMANDS_BIT) {
        gl_error(gl, GL_INVALID_VALUE, "invalid flags");
        return js_number(GL_WAIT_FAILED);
    }
    if (w->a[2].ul) {
        gl_error(gl, GL_INVALID_OPERATION, "the timeout is longer than the longest, which is 0");
        return js_number(GL_WAIT_FAILED);
    }
    return js_number(s->done ? GL_ALREADY_SIGNALED : GL_TIMEOUT_EXPIRED);
}

WEB_OP(WebGL2RenderingContextBase, waitSync) {
    GL_BEGIN(JS_UNDEFINED);
    if (!gl_owns(gl, w->a[0].p))
        return JS_UNDEFINED;
    if (U(1) || L(2) != -1)
        gl_error(gl, GL_INVALID_VALUE, "invalid flags or timeout");
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, getSyncParameter) {
    GL_BEGIN(JS_NULL);
    const GLSync* s = w->a[0].p;
    if (!gl_owns(gl, s))
        return JS_NULL;
    switch (U(1)) {
    case GL_OBJECT_TYPE:
        return js_number(GL_SYNC_FENCE);
    case GL_SYNC_STATUS:
        return js_number(s->done ? GL_SIGNALED : GL_UNSIGNALED);
    case GL_SYNC_CONDITION:
        return js_number(GL_SYNC_GPU_COMMANDS_COMPLETE);
    case GL_SYNC_FLAGS:
        return js_int(0);
    default:
        gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
        return JS_NULL;
    }
}

/**
 * Do bindBufferBase and bindBufferRange.
 * @param w (WCall*)
 * @param part (bool)
 * @return (JSValue)
 */
static JSValue bind_range(WCall* w, bool part) {
    GL_BEGIN(JS_UNDEFINED);
    GLBuffer* b       = w->a[2].p;
    const bool blocks = U(0) == GL_UNIFORM_BUFFER;
    if (!gl_owns(gl, b))
        return JS_UNDEFINED;
    if (!blocks && U(0) != GL_TRANSFORM_FEEDBACK_BUFFER) {
        gl_error(gl, GL_INVALID_ENUM, "invalid target");
        return JS_UNDEFINED;
    }
    const i64 at = part ? L(3) : 0, size = part ? L(4) : 0;
    if (U(1) >= (blocks ? GLSL_BLOCKS * 2 : GLSL_FEEDBACKS) ||
        (part && b && (at < 0 || size <= 0 || at % (blocks ? 256 : 4) || (!blocks && size % 4)))) {
        gl_error(gl, GL_INVALID_VALUE, "index, offset or size out of range");
        return JS_UNDEFINED;
    }
    if (!blocks && gl->feedback->active) {
        gl_error(gl, GL_INVALID_OPERATION, "transform feedback is active");
        return JS_UNDEFINED;
    }
    if (b && b->holds == 1) {
        gl_error(gl, GL_INVALID_OPERATION, "buffers of indices can not be used for something else");
        return JS_UNDEFINED;
    }
    if (b) {
        b->holds   = 2;
        b->h.bound = true;
    }
    const GLRange r = {.buffer = b, .at = at, .size = size};
    if (blocks) {
        gl->blocks[U(1)] = r;
        gl->b_uniform    = b;
        gl->dirty_blocks = true;
    } else {
        gl->feedback->b[U(1)] = r;
        gl->b_feedback        = b;
    }
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, bindBufferBase) { return bind_range(w, false); }

WEB_OP(WebGL2RenderingContextBase, bindBufferRange) { return bind_range(w, true); }

WEB_OP(WebGL2RenderingContextBase, getIndexedParameter) {
    GL_BEGIN(JS_NULL);
    const u32 name    = U(0);
    const bool blocks = name == GL_UNIFORM_BUFFER_BINDING || name == GL_UNIFORM_BUFFER_START ||
                        name == GL_UNIFORM_BUFFER_SIZE;
    if (!blocks && name != GL_TRANSFORM_FEEDBACK_BUFFER_BINDING &&
        name != GL_TRANSFORM_FEEDBACK_BUFFER_START && name != GL_TRANSFORM_FEEDBACK_BUFFER_SIZE) {
        gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
        return JS_NULL;
    }
    if (U(1) >= (blocks ? GLSL_BLOCKS * 2 : GLSL_FEEDBACKS)) {
        gl_error(gl, GL_INVALID_VALUE, "index out of range");
        return JS_NULL;
    }
    const GLRange* r = blocks ? &gl->blocks[U(1)] : &gl->feedback->b[U(1)];
    if (name == GL_UNIFORM_BUFFER_BINDING || name == GL_TRANSFORM_FEEDBACK_BUFFER_BINDING)
        return web_obj_js(r->buffer);
    const bool start =
        name == GL_UNIFORM_BUFFER_START || name == GL_TRANSFORM_FEEDBACK_BUFFER_START;
    return js_number((f64)(start ? r->at : r->size));
}

/**
 * Mark the buffers and the program of a transform feedback.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void feedback_trace(JSTracer* t, void* p) {
    const GLFeedback* f = p;
    gl_trace(t, f->program);
    for (int i = 0; i < GLSL_FEEDBACKS; i++)
        gl_trace(t, f->b[i].buffer);
}

WEB_CLASS(WebGLTransformFeedback, .trace = feedback_trace, .finalize = gl_object_finalize);

WEB_OP(WebGL2RenderingContextBase, createTransformFeedback) {
    GL* gl        = w->self;
    GLFeedback* f = gl_object_new(gl, WI_WebGLTransformFeedback, sizeof *f);
    f->h.deleted  = gl->lost;
    return f->h.o.self;
}

WEB_OP(WebGL2RenderingContextBase, deleteTransformFeedback) {
    GL* gl        = w->self;
    GLFeedback* f = w->a[0].p;
    if (gl->lost || !f || !gl_usable(gl, f))
        return JS_UNDEFINED;
    if (f->active) {
        gl_error(gl, GL_INVALID_OPERATION, "transform feedback is active");
        return JS_UNDEFINED;
    }
    if (gl->feedback == f)
        gl->feedback = gl->own_feedback;
    f->h.deleted = true;
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, isTransformFeedback) {
    const GLFeedback* f = w->a[0].p;
    const GL* gl        = w->self;
    return js_bool(!gl->lost && f && f->h.context == gl->number && f->h.bound && !f->h.deleted);
}

WEB_OP(WebGL2RenderingContextBase, bindTransformFeedback) {
    GL_BEGIN(JS_UNDEFINED);
    GLFeedback* f = w->a[1].p;
    if (!gl_owns(gl, f))
        return JS_UNDEFINED;
    if (U(0) != GL_TRANSFORM_FEEDBACK) {
        gl_error(gl, GL_INVALID_ENUM, "invalid target");
        return JS_UNDEFINED;
    }
    if (gl->feedback->active && !gl->feedback->paused) {
        gl_error(gl, GL_INVALID_OPERATION, "transform feedback is active");
        return JS_UNDEFINED;
    }
    if (f)
        f->h.bound = true;
    gl->feedback = f ? f : gl->own_feedback;
    return JS_UNDEFINED;
}

/**
 * Note in the buffers of transform feedback that it is active, or no longer.
 * @param f (GLFeedback*)
 * @param on (bool)
 * @return (void)
 */
static void activate(GLFeedback* f, bool on) {
    f->active = on;
    f->paused = false;
    for (int i = 0; i < GLSL_FEEDBACKS; i++)
        if (f->b[i].buffer)
            f->b[i].buffer->captures = on;
}

WEB_OP(WebGL2RenderingContextBase, beginTransformFeedback) {
    GL_BEGIN(JS_UNDEFINED);
    GLFeedback* f      = gl->feedback;
    const GLProgram* p = gl->program;
    if (U(0) != GL_POINTS && U(0) != GL_LINES && U(0) != GL_TRIANGLES) {
        gl_error(gl, GL_INVALID_ENUM, "invalid mode");
        return JS_UNDEFINED;
    }
    bool ready = !f->active && p && p->p->feedback.n;
    for (size_t i = 0; ready && i < (p->p->interleaved ? 1 : p->p->feedback.n); i++)
        ready &= f->b[i].buffer != NULL;
    for (int i = 1; ready && i < GLSL_FEEDBACKS; i++)
        for (int k = 0; k < i; k++)
            ready &= !f->b[i].buffer || f->b[i].buffer != f->b[k].buffer;
    if (!ready) {
        gl_error(gl, GL_INVALID_OPERATION,
                 "active already, without a program or buffer, or with one twice");
        return JS_UNDEFINED;
    }
    activate(f, true);
    f->mode    = U(0);
    f->written = 0;
    f->program = gl->program;
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, endTransformFeedback) {
    GL_BEGIN(JS_UNDEFINED);
    GLFeedback* f = gl->feedback;
    if (!f->active) {
        gl_error(gl, GL_INVALID_OPERATION, "transform feedback is not active");
        return JS_UNDEFINED;
    }
    activate(f, false);
    f->program = NULL;
    return JS_UNDEFINED;
}

/**
 * Pause transform feedback, or go on.
 * @param w (WCall*)
 * @param on (bool)
 * @return (JSValue)
 */
static JSValue pause(WCall* w, bool on) {
    GL_BEGIN(JS_UNDEFINED);
    GLFeedback* f = gl->feedback;
    if (!f->active || f->paused == on || (!on && gl->program != f->program))
        gl_error(gl, GL_INVALID_OPERATION, "transform feedback is not active, or is so already");
    else
        f->paused = on;
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, pauseTransformFeedback) { return pause(w, true); }

WEB_OP(WebGL2RenderingContextBase, resumeTransformFeedback) { return pause(w, false); }
