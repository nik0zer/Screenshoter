#pragma once
#include <gst/gst.h>

// Returns a source bin with the same format and gain for both Windows inputs.
GstElement *createProjectionAudioInput(bool loopback, GError **error);
