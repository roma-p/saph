#include "ofx/host.h"
#include "common/defines.h"
#include "common/effect.h"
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

// Whether the host is Flame (its name or label says so, whatever the case).
int ms_host_is_flame(void) {
    if (!ofx_host || !ms_prop)
        return 0;
    static const char *const props[] = {kOfxPropName, kOfxPropLabel};
    for (int k = 0; k < 2; ++k) {
        char *text = NULL;
        if (ms_prop->propGetString(ofx_host->host, props[k], 0, &text) != kOfxStatOK || !text)
            continue;
        for (const char *c = text; *c; ++c)
            if ((c[0] | 32) == 'f' && (c[1] | 32) == 'l' && (c[2] | 32) == 'a' &&
                (c[3] | 32) == 'm' && (c[4] | 32) == 'e')
                return 1;
    }
    return 0;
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
    ++loaded_count;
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
