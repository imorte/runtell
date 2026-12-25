/*
 * Layout of a segment, shared by the writing and the reading side.
 *
 *   u32 used      bytes taken, including this header
 *   u32 unused
 *   records, each aligned to 8 bytes:
 *     u32 size    of the whole record, including these two fields
 *     u32 ready   RT_RECORD_READY once the record is written completely
 *     payload     see encode() in segment_write.c
 */
#ifndef RUNTELL_SEGMENT_LAYOUT_H
#define RUNTELL_SEGMENT_LAYOUT_H

#define RT_SEGMENT_HEADER 8u
#define RT_RECORD_HEADER 8u
#define RT_RECORD_READY 0x79646572u

#endif
