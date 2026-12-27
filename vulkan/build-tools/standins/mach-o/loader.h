/* Mach-O declarations for object checks only */
enum { MH_MAGIC, MH_CIGAM, MH_MAGIC_64, MH_CIGAM_64, LC_UUID };
struct mach_header { unsigned magic,ncmds; };
struct mach_header_64 { unsigned words[8]; };
struct load_command { unsigned cmd,cmdsize; };
struct uuid_command { unsigned cmd,cmdsize; unsigned char uuid[16]; };
