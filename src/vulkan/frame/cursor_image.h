#pragma once
#include "efmi/resources.h"
#include <windows.h>

namespace ef::vk {
// The two bitmaps of the system cursor as images for scripts. A colour
// cursor has both. A black and white one has only a mask of twice its
// height. Rows run from the bottom up, as in the DX11 loader.
struct CursorImages {
    std::shared_ptr<Data> mask,color;
};
CursorImages cursor_images(HCURSOR cursor);
}
