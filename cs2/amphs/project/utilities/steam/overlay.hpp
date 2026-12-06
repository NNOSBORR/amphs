#pragma once

namespace steam {
// Returns true when Steam accepts the request; page loading is asynchronous.
// Never starts an external browser or initializes a second Steam session.
bool open_overlay_web_page(const char* url);
}
