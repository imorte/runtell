/* The private buffer of rt_writer. */
#ifndef RUNTELL_WRITER_H
#define RUNTELL_WRITER_H

#include "gzip.h"
#include "text.h"

struct rt_writer_buffer {
    FILE *out;
    rt_gzip *gzip; /* NULL if the record is not compressed */
    rt_text text;
};

#endif
