#pragma once

// Optional visual editor (ENABLE_EDITOR). The filter works the same without it.

#include <obs-module.h>

#include <memory>

namespace snp {

class TelemetryBuffer;

namespace editor {

// UI thread (properties button). Opens, or raises, the editor of this filter instance.
void open(const void *instance, obs_source_t *filter, std::shared_ptr<TelemetryBuffer> telemetry);

// Any thread (filter destroy). Closes the editor of this instance, if open.
void close(const void *instance);

// UI thread (module unload)
void close_all();

} // namespace editor
} // namespace snp
