#ifndef TAB_BODY_OUT_H
#define TAB_BODY_OUT_H

#include "out.h"
#include "view.h"

/* Writes all that follows the size of a picture in the file. It may close the view. False without memory. */
bool tab_write_body(tab_pool *pool, tab_out *o, tab_view *v);

#endif
