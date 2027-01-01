/*
 * Fills in the application CRC of a flash image (see uart_bootloader/layout.h).
 *
 * The header at 0xc000 names the application region in 256-byte chunks.  The
 * last four bytes of that region are M (configuration start / 256) and the
 * CRC16, both little-endian.  The CRC is the OpnLS image CRC: reflected
 * polynomial 0xA001, initial value 0, stored complemented.  Running it over
 * the whole region, including the stored bytes, leaves the residue 0xB001.
 * That is the check the bootloader makes before it starts the application.
 *
 * The region ends where the configuration starts, so the CRC covers the code,
 * the web UI data and the configuration.  toolchain/bin/utils/imagebuilder writes the
 * header and M, and leaves the CRC bytes erased; this tool fills them in.
 *
 * Nothing at the end of the image is touched: the application region CRC and
 * the fw_updater CRC at 0xbffe are the only checks the bootloader needs.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>


/* Use a 4MB buffer, the same as the flash rom size */
#define BUFFER_SIZE 0x400000
static uint8_t buffer[BUFFER_SIZE];

/* The application header the bootloader reads (see uart_bootloader/layout.h). */
#define APP_START	0xc000UL


static uint16_t crc16_update(uint16_t crc, uint8_t a)
{
	crc ^= a;
	for (int i = 0; i < 8; ++i)
		crc = crc & 1 ? (crc >> 1) ^ 0xA001 : crc >> 1;

	return crc;
}


int main(int argc, char **argv)
{
	uint32_t chunks, region_end, crc_pos, m_chunks;
	uint16_t app_crc = 0;
	size_t filesize;

	if (argc < 2) {
		printf("Usage: crc_calculator IMAGE\n");
		return 5;
	}

	FILE *inptr = fopen(argv[1], "r+b");
	if (inptr == NULL) {
		printf("Cannot open input file %s\n", argv[1]);
		return 5;
	}

	fseek(inptr, 0L, SEEK_END);
	filesize = (size_t)ftell(inptr);
	rewind(inptr);
	printf("Input file size: %zu\n", filesize);
	if (filesize > BUFFER_SIZE) {
		printf("File too large.\n");
		fclose(inptr);
		return 5;
	}
	size_t bytes_read = fread(buffer, 1, filesize, inptr);
	printf("Bytes read: %zu\n", bytes_read);
	if (bytes_read != filesize) {
		printf("Error reading input file.\n");
		fclose(inptr);
		return 5;
	}

	if (filesize < APP_START + 2) {
		printf("File is too small to hold the application header\n");
		fclose(inptr);
		return 5;
	}
	chunks = (uint8_t)buffer[APP_START] |
		 ((uint32_t)(uint8_t)buffer[APP_START + 1] << 8);
	if (chunks == 0 || chunks == 0xffff) {
		printf("Application header N=0x%x names no region\n",
		       (unsigned)chunks);
		fclose(inptr);
		return 5;
	}
	region_end = APP_START + chunks * 256;
	crc_pos = region_end - 2;
	if (region_end > filesize) {
		printf("Application region 0x%x-0x%x runs past the "
		       "0x%x-byte file\n", (unsigned)APP_START,
		       region_end - 1, (unsigned)filesize);
		fclose(inptr);
		return 5;
	}
	/* The four bytes before the CRC are the configuration pointer, and
	 * the region ends where the configuration starts.  A configuration
	 * that grew into them would make the bootloader look somewhere
	 * else, so refuse to stamp a region that is already broken. */
	m_chunks = (uint8_t)buffer[crc_pos - 2] |
		((uint32_t)(uint8_t)buffer[crc_pos - 1] << 8);
	if (m_chunks * 256 != region_end) {
		printf("Application region ends at 0x%x, but M at 0x%x is "
		       "0x%x (0x%x); it has been overwritten\n",
		       (unsigned)region_end, (unsigned)(crc_pos - 2),
		       (unsigned)m_chunks, (unsigned)(m_chunks * 256));
		fclose(inptr);
		return 5;
	}
	for (uint32_t i = APP_START; i < crc_pos; i++)
		app_crc = crc16_update(app_crc, buffer[i]);
	app_crc ^= 0xffff;

	/* Write the two CRC bytes back in place. */
	if (fseek(inptr, (long)crc_pos, SEEK_SET) != 0) {
		printf("Cannot seek to 0x%x: %s\n", (unsigned)crc_pos,
		       strerror(errno));
		fclose(inptr);
		return 5;
	}
	buffer[crc_pos] = app_crc & 0xff;
	buffer[crc_pos + 1] = app_crc >> 8;
	if (fwrite(buffer + crc_pos, 1, 2, inptr) != 2) {
		printf("Error writing input file.\n");
		fclose(inptr);
		return 5;
	}
	fclose(inptr);

	printf("Application: N=%u (0x%x bytes), CRC 0x%04x at 0x%x\n",
	       (unsigned)chunks, (unsigned)(chunks * 256), app_crc,
	       (unsigned)crc_pos);

	return 0;
}
