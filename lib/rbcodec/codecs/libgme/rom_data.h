// Common aspects of emulators which use rom data

// Game_Music_Emu 0.5.2
#ifndef ROM_DATA_H
#define ROM_DATA_H

#include "blargg_common.h"
#include "blargg_source.h"

// ROM data handler, used by several Classic_Emu derivitives. Loads file data
// with padding on both sides, allowing direct use in bank mapping. The main purpose
// is to allow all file data to be loaded with only one read() call (for efficiency).

extern const char gme_wrong_file_type []; // declared in gme.h

enum { pad_extra = 8 };
enum { max_bank_size = 0x4000 };
enum { max_pad_size = max_bank_size + pad_extra };
enum { max_rom_size = 2 * max_pad_size };

// The tail of an emulator whose pages are of bank_size: its rom_size
#define rom_tail_size( bank_size ) (2 * ((bank_size) + pad_extra))

struct  Rom_Data {
	byte* file_data;
	unsigned file_size;
	
	int rom_addr;
	int bank_size;
	int rom_size;
	unsigned pad_size;
	int mask;
	int size; // TODO: eliminate
	int rsize_;
	
	// Unmapped space
	byte unmapped [max_rom_size];

	// rom_size bytes: the data's last pad_size bytes, then fill, what a page
	// that runs past the end of the data reads. No page starts at or past
	// that end, so one reads within these.
	byte* tail;
};

// Initialize rom, of pages of bank_size, with its tail of
// rom_tail_size( bank_size ) bytes
static inline void Rom_init( struct Rom_Data* this, int bank_size, byte* tail )
{
	this->bank_size = bank_size;
	this->pad_size = this->bank_size + pad_extra;
	this->rom_size = 2 * this->pad_size;
	this->tail = tail;
}

// Load file data, using already-loaded header 'h' if not NULL. Copy header
// from loaded file data into *out and fill unmapped bytes with 'fill'.
blargg_err_t Rom_load( struct Rom_Data* this, const void* data, long size, int header_size, void* header_out, int fill );

// Set address that file data should start at
void Rom_set_addr( struct Rom_Data* this, int addr );

// Mask address to nearest power of two greater than size()
static inline int mask_addr( int addr, int mask )
{
	#ifdef check
		check( addr <= mask );
	#endif
	return addr & mask;
}

// Pointer to page starting at addr, of pad_size bytes. Returns unmapped() if
// outside data, and a page of tail if it runs past the data's end.
static inline byte* Rom_at_addr( struct Rom_Data* this, int addr )
{
	unsigned offset = mask_addr( addr, this->mask ) - this->rom_addr;
	if ( offset > (unsigned) (this->rsize_ - this->pad_size) )
		offset = 0; // unmapped
			
	if ( offset < this->pad_size ) return &this->unmapped [offset];
	else if ( offset > this->file_size ) return &this->tail [offset - this->file_size];
	else return &this->file_data [offset - this->pad_size];
}


#ifndef GME_APU_HOOK
	#define GME_APU_HOOK( emu, addr, data ) ((void) 0)
#endif

#ifndef GME_FRAME_HOOK
	#define GME_FRAME_HOOK( emu ) ((void) 0)
#else
	#define GME_FRAME_HOOK_DEFINED 1
#endif

#endif
