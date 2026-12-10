#include "ofx/host.h"

#include <stdio.h>

#include "common/defines.h"
#include "common/effect.h"
#include "common/log.h"
#include "engine/engine.h"

static const OfxHost *ofx_host; // given by setHost
const OfxPropertySuiteV1 *ms_prop;
const OfxImageEffectSuiteV1 *ms_effect;
const OfxParameterSuiteV1 *ms_param;
const OfxMessageSuiteV1 *ms_message;
const OfxDrawSuiteV1 *ms_draw;
const OfxInteractSuiteV1 *ms_interact;

static int loaded_count;

void ms_set_host(OfxHost *host) { ofx_host = host; }

// The host and what it leaves out of what the plugin can use, once per process and in the log
// file only (hosts load and unload plugins many times, a render process too): hosts tested only
// at the studio show it there.
static void log_host(void) {
    static int logged;
    if (logged)
        return;
    logged = 1;
    char *name = "?", *version = "?";
    ms_prop->propGetString(ofx_host->host, kOfxPropName, 0, &name);
    ms_prop->propGetString(ofx_host->host, kOfxPropVersionLabel, 0, &version);
    char missing[256] = "";
    size_t used = 0;
    const struct {
        int present;
        const char *name;
    } optional[] = {
        {ms_param->paramGetNumKeys != NULL, "paramGetNumKeys"},
        {ms_param->paramEditBegin != NULL && ms_param->paramEditEnd != NULL, "paramEditBegin"},
        {ms_message != NULL, "message suite"},
        {ms_draw != NULL, "draw suite"},
        {ms_interact != NULL && ms_interact->interactRedraw != NULL, "interactRedraw"},
    };
    for (size_t i = 0; i < sizeof optional / sizeof optional[0] && used < sizeof missing; ++i)
        if (!optional[i].present)
            used +=
                (size_t)snprintf(missing + used, sizeof missing - used, " %s", optional[i].name);
    // (render scales other than 1 and draft renders: whether the host says it may ask for them,
    // -1 when it does not say)
    int scales = -1, draft = -1;
    ms_prop->propGetInt(ofx_host->host, kOfxImageEffectPropSupportsMultiResolution, 0, &scales);
    ms_prop->propGetInt(ofx_host->host, kOfxImageEffectPropRenderQualityDraft, 0, &draft);
    ms_log_file("host %s %s; without:%s; multi-resolution %d, draft %d", name, version,
                used ? missing : " nothing", scales, draft);
}

OfxStatus ms_load(void) {
    if (!ofx_host)
        return kOfxStatErrMissingHostFeature;
    ms_prop = ofx_host->fetchSuite(ofx_host->host, kOfxPropertySuite, 1);
    ms_effect = ofx_host->fetchSuite(ofx_host->host, kOfxImageEffectSuite, 1);
    ms_param = ofx_host->fetchSuite(ofx_host->host, kOfxParameterSuite, 1);
    ms_message = ofx_host->fetchSuite(ofx_host->host, kOfxMessageSuite, 1);   // optional
    ms_draw = ofx_host->fetchSuite(ofx_host->host, kOfxDrawSuite, 1);         // optional
    ms_interact = ofx_host->fetchSuite(ofx_host->host, kOfxInteractSuite, 1); // optional
    if (!ms_prop || !ms_effect || !ms_param)
        return kOfxStatErrMissingHostFeature;
    if (loaded_count++ == 0)
        log_host();
    return kOfxStatOK;
}

OfxStatus ms_unload(void) {
    if (loaded_count == 0)
        return kOfxStatOK;
    --loaded_count;
    if (loaded_count == 0) {
        ms_effects_release();
        ms_engine_shutdown();
    }
    return kOfxStatOK;
}

MS_EXPORT int OfxGetNumberOfPlugins(void) { return ms_effect_count; }

MS_EXPORT OfxPlugin *OfxGetPlugin(int nth) { return ms_ofx_plugin(nth); }
