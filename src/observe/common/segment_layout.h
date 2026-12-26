/*
 * Layout of a segment, shared by the writing and the reading side.
 *
 *   u32 used      bytes taken, including this header
 *   u32 free for the observer, not read here
 *   records, each aligned to 8 bytes:
 *     u32 size    of the whole record, including these two fields
 *     u32 ready   RT_RECORD_READY once the record is written completely, RT_RECORD_OFF
 *                 while it does not count
 *     payload     see encode() in segment_write.c
 */
#ifndef RUNTELL_SEGMENT_LAYOUT_H
#define RUNTELL_SEGMENT_LAYOUT_H

#define RT_SEGMENT_HEADER 8u
#define RT_RECORD_HEADER 8u
#define RT_RECORD_READY 0x79646572u
#define RT_RECORD_OFF 0x2066666fu
#define RT_RECORD_TIME (RT_RECORD_HEADER + 12u) /* after the type and the process */

#endif
