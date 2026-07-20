#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <linux/gpio.h>
#include <linux/spi/spidev.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define LCD_WIDTH  320U
#define LCD_HEIGHT 480U
#define SPI_CHUNK  4096U

#define DEFAULT_SPI_DEVICE "/dev/spidev1.0"
#define DEFAULT_SPEED_HZ   4000000U

#define DEFAULT_RESET_CHIP "/dev/gpiochip1"
#define DEFAULT_RESET_LINE 6U
#define DEFAULT_DC_CHIP    "/dev/gpiochip1"
#define DEFAULT_DC_LINE    7U
#define DEFAULT_BL_CHIP    "/dev/gpiochip0"
#define DEFAULT_BL_LINE    37U

struct gpio_line {
	int chip_fd;
	int line_fd;
	const char *chip_path;
	unsigned int offset;
};

struct lcd {
	int spi_fd;
	uint32_t speed_hz;
	struct gpio_line reset;
	struct gpio_line dc;
	struct gpio_line backlight;
	bool backlight_requested;
	bool keep_backlight;
};

struct options {
	const char *spi_device;
	uint32_t speed_hz;
	const char *mode;
	unsigned int hold_seconds;
	unsigned int loops;
	const char *reset_chip;
	unsigned int reset_line;
	const char *dc_chip;
	unsigned int dc_line;
	const char *backlight_chip;
	unsigned int backlight_line;
	bool no_backlight_control;
	bool keep_backlight;
};

struct init_command {
	uint8_t command;
	const uint8_t *data;
	size_t data_length;
	unsigned int delay_ms;
};

static volatile sig_atomic_t stop_requested;

static const uint8_t init_36[] = { 0x08 };
static const uint8_t init_3a[] = { 0x05 };
static const uint8_t init_f0_c3[] = { 0xc3 };
static const uint8_t init_f0_96[] = { 0x96 };
static const uint8_t init_b4[] = { 0x01 };
static const uint8_t init_b7[] = { 0xc6 };
static const uint8_t init_c0[] = { 0x80, 0x45 };
static const uint8_t init_c1[] = { 0x13 };
static const uint8_t init_c2[] = { 0xa7 };
static const uint8_t init_c5[] = { 0x0a };
static const uint8_t init_e8[] = {
	0x40, 0x8a, 0x00, 0x00, 0x29, 0x19, 0xa5, 0x33
};
static const uint8_t init_e0[] = {
	0xd0, 0x08, 0x0f, 0x06, 0x06, 0x33, 0x30,
	0x33, 0x47, 0x17, 0x13, 0x13, 0x2b, 0x31
};
static const uint8_t init_e1[] = {
	0xd0, 0x0a, 0x11, 0x0b, 0x09, 0x07, 0x2f,
	0x33, 0x47, 0x38, 0x15, 0x16, 0x2c, 0x32
};
static const uint8_t init_f0_3c[] = { 0x3c };
static const uint8_t init_f0_69[] = { 0x69 };

/*
 * Official Luckfox sequence, cross-checked against st7796s.bin.
 * 0x3a=0x05 selects RGB565; 0x36=0x08 selects portrait+BGR.
 */
static const struct init_command luckfox_init[] = {
	{ 0x11, NULL,       0,                 120 },
	{ 0x36, init_36,    sizeof(init_36),     0 },
	{ 0x3a, init_3a,    sizeof(init_3a),     0 },
	{ 0xf0, init_f0_c3, sizeof(init_f0_c3),  0 },
	{ 0xf0, init_f0_96, sizeof(init_f0_96),  0 },
	{ 0xb4, init_b4,    sizeof(init_b4),     0 },
	{ 0xb7, init_b7,    sizeof(init_b7),     0 },
	{ 0xc0, init_c0,    sizeof(init_c0),     0 },
	{ 0xc1, init_c1,    sizeof(init_c1),     0 },
	{ 0xc2, init_c2,    sizeof(init_c2),     0 },
	{ 0xc5, init_c5,    sizeof(init_c5),     0 },
	{ 0xe8, init_e8,    sizeof(init_e8),     0 },
	{ 0xe0, init_e0,    sizeof(init_e0),     0 },
	{ 0xe1, init_e1,    sizeof(init_e1),     0 },
	{ 0xf0, init_f0_3c, sizeof(init_f0_3c),  0 },
	{ 0xf0, init_f0_69, sizeof(init_f0_69),  0 },
	{ 0x21, NULL,       0,                   0 },
	{ 0x11, NULL,       0,                 100 },
	{ 0x29, NULL,       0,                 100 },
};

static void signal_handler(int signal_number)
{
	(void)signal_number;
	stop_requested = 1;
}

static void sleep_ms(unsigned int milliseconds)
{
	struct timespec requested = {
		.tv_sec = (time_t)(milliseconds / 1000U),
		.tv_nsec = (long)(milliseconds % 1000U) * 1000000L,
	};

	while (nanosleep(&requested, &requested) < 0 && errno == EINTR) {
		if (stop_requested)
			break;
	}
}

static double monotonic_seconds(void)
{
	struct timespec now;

	if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
		return 0.0;
	return (double)now.tv_sec + (double)now.tv_nsec / 1000000000.0;
}

static void gpio_line_init(struct gpio_line *line)
{
	line->chip_fd = -1;
	line->line_fd = -1;
	line->chip_path = NULL;
	line->offset = 0;
}

static int gpio_request_output(struct gpio_line *line, const char *chip_path,
			       unsigned int offset, unsigned int initial_value,
			       const char *consumer)
{
	struct gpiohandle_request request;

	memset(&request, 0, sizeof(request));
	line->chip_path = chip_path;
	line->offset = offset;
	line->chip_fd = open(chip_path, O_RDONLY | O_CLOEXEC);
	if (line->chip_fd < 0) {
		fprintf(stderr, "open(%s): %s\n", chip_path, strerror(errno));
		return -1;
	}

	request.lineoffsets[0] = offset;
	request.flags = GPIOHANDLE_REQUEST_OUTPUT;
	request.default_values[0] = initial_value ? 1U : 0U;
	request.lines = 1;
	snprintf(request.consumer_label, sizeof(request.consumer_label),
		 "%s", consumer);

	if (ioctl(line->chip_fd, GPIO_GET_LINEHANDLE_IOCTL, &request) < 0) {
		fprintf(stderr, "request %s line %u: %s\n",
			chip_path, offset, strerror(errno));
		close(line->chip_fd);
		line->chip_fd = -1;
		return -1;
	}

	line->line_fd = request.fd;
	return 0;
}

static int gpio_set(struct gpio_line *line, unsigned int value)
{
	struct gpiohandle_data data;

	if (line->line_fd < 0) {
		errno = EBADF;
		return -1;
	}
	memset(&data, 0, sizeof(data));
	data.values[0] = value ? 1U : 0U;
	if (ioctl(line->line_fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &data) < 0) {
		fprintf(stderr, "set %s line %u=%u: %s\n",
			line->chip_path, line->offset, value, strerror(errno));
		return -1;
	}
	return 0;
}

static void gpio_release(struct gpio_line *line)
{
	if (line->line_fd >= 0)
		close(line->line_fd);
	if (line->chip_fd >= 0)
		close(line->chip_fd);
	gpio_line_init(line);
}

static int spi_write_chunks(struct lcd *lcd, const uint8_t *buffer,
			    size_t length)
{
	size_t offset = 0;

	while (offset < length) {
		size_t chunk = length - offset;
		struct spi_ioc_transfer transfer;
		int result;

		if (chunk > SPI_CHUNK)
			chunk = SPI_CHUNK;
		memset(&transfer, 0, sizeof(transfer));
		transfer.tx_buf = (uintptr_t)(buffer + offset);
		transfer.len = (uint32_t)chunk;
		transfer.speed_hz = lcd->speed_hz;
		transfer.bits_per_word = 8;

		result = ioctl(lcd->spi_fd, SPI_IOC_MESSAGE(1), &transfer);
		if (result < 0) {
			fprintf(stderr, "SPI transfer failed at offset %zu: %s\n",
				offset, strerror(errno));
			return -1;
		}
		if ((size_t)result != chunk) {
			fprintf(stderr,
				"short SPI transfer: expected %zu, transferred %d\n",
				chunk, result);
			return -1;
		}
		offset += chunk;
	}
	return 0;
}

static int lcd_command(struct lcd *lcd, uint8_t command,
		       const uint8_t *data, size_t data_length)
{
	if (gpio_set(&lcd->dc, 0) < 0)
		return -1;
	if (spi_write_chunks(lcd, &command, 1) < 0)
		return -1;
	if (data_length > 0) {
		if (gpio_set(&lcd->dc, 1) < 0)
			return -1;
		if (spi_write_chunks(lcd, data, data_length) < 0)
			return -1;
	}
	return 0;
}

static int lcd_hardware_reset(struct lcd *lcd)
{
	if (gpio_set(&lcd->reset, 1) < 0)
		return -1;
	sleep_ms(10);
	if (gpio_set(&lcd->reset, 0) < 0)
		return -1;
	sleep_ms(20);
	if (gpio_set(&lcd->reset, 1) < 0)
		return -1;
	sleep_ms(120);
	return 0;
}

static int lcd_initialize(struct lcd *lcd)
{
	size_t index;

	if (lcd_hardware_reset(lcd) < 0)
		return -1;
	for (index = 0; index < sizeof(luckfox_init) / sizeof(luckfox_init[0]);
	     ++index) {
		const struct init_command *entry = &luckfox_init[index];

		if (lcd_command(lcd, entry->command, entry->data,
				entry->data_length) < 0)
			return -1;
		if (entry->delay_ms)
			sleep_ms(entry->delay_ms);
	}
	if (lcd->backlight_requested && gpio_set(&lcd->backlight, 1) < 0)
		return -1;
	return 0;
}

static int lcd_set_window(struct lcd *lcd, unsigned int x_start,
			  unsigned int y_start, unsigned int x_end,
			  unsigned int y_end)
{
	uint8_t columns[4];
	uint8_t rows[4];

	if (x_start > x_end || x_end >= LCD_WIDTH ||
	    y_start > y_end || y_end >= LCD_HEIGHT) {
		fprintf(stderr, "invalid LCD window (%u,%u)-(%u,%u)\n",
			x_start, y_start, x_end, y_end);
		return -1;
	}

	columns[0] = (uint8_t)(x_start >> 8);
	columns[1] = (uint8_t)x_start;
	columns[2] = (uint8_t)(x_end >> 8);
	columns[3] = (uint8_t)x_end;
	rows[0] = (uint8_t)(y_start >> 8);
	rows[1] = (uint8_t)y_start;
	rows[2] = (uint8_t)(y_end >> 8);
	rows[3] = (uint8_t)y_end;

	if (lcd_command(lcd, 0x2a, columns, sizeof(columns)) < 0)
		return -1;
	if (lcd_command(lcd, 0x2b, rows, sizeof(rows)) < 0)
		return -1;
	return lcd_command(lcd, 0x2c, NULL, 0);
}

static uint16_t rgb565(uint8_t red, uint8_t green, uint8_t blue)
{
	return (uint16_t)(((uint16_t)(red & 0xf8U) << 8) |
			  ((uint16_t)(green & 0xfcU) << 3) |
			  ((uint16_t)blue >> 3));
}

static int lcd_fill_rect(struct lcd *lcd, unsigned int x, unsigned int y,
			 unsigned int width, unsigned int height,
			 uint8_t red, uint8_t green, uint8_t blue)
{
	uint8_t block[SPI_CHUNK];
	uint16_t color;
	size_t pixel_count;
	size_t pixels_per_block = sizeof(block) / 2U;
	size_t remaining;
	size_t index;

	if (width == 0 || height == 0 ||
	    x + width > LCD_WIDTH || y + height > LCD_HEIGHT)
		return -1;
	if (lcd_set_window(lcd, x, y, x + width - 1U, y + height - 1U) < 0)
		return -1;

	color = rgb565(red, green, blue);
	for (index = 0; index < sizeof(block); index += 2U) {
		block[index] = (uint8_t)(color >> 8);
		block[index + 1U] = (uint8_t)color;
	}

	if (gpio_set(&lcd->dc, 1) < 0)
		return -1;
	pixel_count = (size_t)width * height;
	remaining = pixel_count;
	while (remaining > 0) {
		size_t pixels = remaining;

		if (pixels > pixels_per_block)
			pixels = pixels_per_block;
		if (spi_write_chunks(lcd, block, pixels * 2U) < 0)
			return -1;
		remaining -= pixels;
	}
	return 0;
}

static int lcd_fill(struct lcd *lcd, uint8_t red, uint8_t green, uint8_t blue)
{
	return lcd_fill_rect(lcd, 0, 0, LCD_WIDTH, LCD_HEIGHT,
			     red, green, blue);
}

static int run_solid(struct lcd *lcd, const struct options *options)
{
	static const struct {
		const char *name;
		uint8_t red;
		uint8_t green;
		uint8_t blue;
	} colors[] = {
		{ "red",   255,   0,   0 },
		{ "green",   0, 255,   0 },
		{ "blue",    0,   0, 255 },
		{ "white", 255, 255, 255 },
		{ "black",   0,   0,   0 },
	};
	unsigned int loop;
	size_t index;

	for (loop = 0; loop < options->loops && !stop_requested; ++loop) {
		for (index = 0; index < sizeof(colors) / sizeof(colors[0]);
		     ++index) {
			printf("Displaying %s\n", colors[index].name);
			if (lcd_fill(lcd, colors[index].red, colors[index].green,
				     colors[index].blue) < 0)
				return -1;
			sleep_ms(options->hold_seconds * 1000U);
			if (stop_requested)
				break;
		}
	}
	return 0;
}

static int run_quadrants(struct lcd *lcd, const struct options *options)
{
	if (lcd_fill_rect(lcd, 0, 0, 160, 240, 255, 0, 0) < 0 ||
	    lcd_fill_rect(lcd, 160, 0, 160, 240, 0, 255, 0) < 0 ||
	    lcd_fill_rect(lcd, 0, 240, 160, 240, 0, 0, 255) < 0 ||
	    lcd_fill_rect(lcd, 160, 240, 160, 240, 255, 255, 255) < 0)
		return -1;
	printf("Expected: TL red, TR green, BL blue, BR white\n");
	sleep_ms(options->hold_seconds * 1000U);
	return 0;
}

static int run_bars(struct lcd *lcd, const struct options *options)
{
	static const uint8_t bars[8][3] = {
		{ 255, 255, 255 }, { 255, 255,   0 },
		{   0, 255, 255 }, {   0, 255,   0 },
		{ 255,   0, 255 }, { 255,   0,   0 },
		{   0,   0, 255 }, {   0,   0,   0 },
	};
	unsigned int index;

	for (index = 0; index < 8U; ++index) {
		if (lcd_fill_rect(lcd, index * 40U, 0, 40, LCD_HEIGHT,
				  bars[index][0], bars[index][1],
				  bars[index][2]) < 0)
			return -1;
	}
	sleep_ms(options->hold_seconds * 1000U);
	return 0;
}

static int run_benchmark(struct lcd *lcd, const struct options *options)
{
	unsigned int loop;
	double start;
	double end;
	double elapsed;
	double bytes;

	printf("Benchmarking %u full frames at %u Hz\n",
	       options->loops, options->speed_hz);
	start = monotonic_seconds();
	for (loop = 0; loop < options->loops && !stop_requested; ++loop) {
		if (lcd_fill(lcd, (loop & 1U) ? 255 : 0,
			     (loop & 2U) ? 255 : 0,
			     (loop & 4U) ? 255 : 0) < 0)
			return -1;
	}
	end = monotonic_seconds();
	elapsed = end - start;
	if (elapsed <= 0.0)
		return -1;
	bytes = (double)loop * LCD_WIDTH * LCD_HEIGHT * 2.0;
	printf("Frames: %u\n", loop);
	printf("Elapsed: %.3f s\n", elapsed);
	printf("Average: %.3f ms/frame\n", elapsed * 1000.0 / loop);
	printf("Measured: %.2f fps, %.2f MiB/s\n",
	       loop / elapsed, bytes / elapsed / (1024.0 * 1024.0));
	sleep_ms(options->hold_seconds * 1000U);
	return 0;
}

static void lcd_cleanup(struct lcd *lcd)
{
	if (lcd->backlight_requested && !lcd->keep_backlight)
		(void)gpio_set(&lcd->backlight, 0);
	if (lcd->spi_fd >= 0)
		close(lcd->spi_fd);
	gpio_release(&lcd->backlight);
	gpio_release(&lcd->dc);
	gpio_release(&lcd->reset);
}

static int lcd_open(struct lcd *lcd, const struct options *options)
{
	uint8_t mode = SPI_MODE_0;
	uint8_t bits = 8;

	memset(lcd, 0, sizeof(*lcd));
	lcd->spi_fd = -1;
	lcd->speed_hz = options->speed_hz;
	lcd->keep_backlight = options->keep_backlight;
	gpio_line_init(&lcd->reset);
	gpio_line_init(&lcd->dc);
	gpio_line_init(&lcd->backlight);

	if (gpio_request_output(&lcd->reset, options->reset_chip,
				options->reset_line, 1, "st7796s-reset") < 0 ||
	    gpio_request_output(&lcd->dc, options->dc_chip,
				options->dc_line, 1, "st7796s-dc") < 0)
		goto error;

	if (!options->no_backlight_control) {
		if (gpio_request_output(&lcd->backlight,
					options->backlight_chip,
					options->backlight_line, 0,
					"st7796s-backlight") < 0)
			goto error;
		lcd->backlight_requested = true;
	}

	lcd->spi_fd = open(options->spi_device, O_RDWR | O_CLOEXEC);
	if (lcd->spi_fd < 0) {
		fprintf(stderr, "open(%s): %s\n",
			options->spi_device, strerror(errno));
		goto error;
	}
	if (ioctl(lcd->spi_fd, SPI_IOC_WR_MODE, &mode) < 0 ||
	    ioctl(lcd->spi_fd, SPI_IOC_WR_BITS_PER_WORD, &bits) < 0 ||
	    ioctl(lcd->spi_fd, SPI_IOC_WR_MAX_SPEED_HZ,
		  &lcd->speed_hz) < 0) {
		fprintf(stderr, "configure %s: %s\n",
			options->spi_device, strerror(errno));
		goto error;
	}
	return 0;

error:
	lcd_cleanup(lcd);
	return -1;
}

static void usage(FILE *stream, const char *program)
{
	fprintf(stream,
		"Usage: %s [options]\n"
		"  --mode MODE       solid|quadrants|bars|benchmark\n"
		"  --spi DEVICE      default " DEFAULT_SPI_DEVICE "\n"
		"  --speed HZ        default 4000000\n"
		"  --hold SECONDS    default 10\n"
		"  --loops COUNT     solid cycles/benchmark frames\n"
		"  --no-backlight-control\n"
		"  --keep-backlight-on\n"
		"  --reset-chip PATH --reset-line N\n"
		"  --dc-chip PATH    --dc-line N\n"
		"  --backlight-chip PATH --backlight-line N\n",
		program);
}

static int parse_unsigned(const char *text, unsigned int *value)
{
	char *end;
	unsigned long parsed;

	errno = 0;
	parsed = strtoul(text, &end, 10);
	if (errno || *text == '\0' || *end != '\0' || parsed > UINT32_MAX)
		return -1;
	*value = (unsigned int)parsed;
	return 0;
}

static int parse_options(int argc, char **argv, struct options *options)
{
	enum {
		OPT_RESET_CHIP = 1000,
		OPT_RESET_LINE,
		OPT_DC_CHIP,
		OPT_DC_LINE,
		OPT_BL_CHIP,
		OPT_BL_LINE,
		OPT_NO_BL,
		OPT_KEEP_BL,
	};
	static const struct option long_options[] = {
		{ "mode", required_argument, NULL, 'm' },
		{ "spi", required_argument, NULL, 's' },
		{ "speed", required_argument, NULL, 'f' },
		{ "hold", required_argument, NULL, 'h' },
		{ "loops", required_argument, NULL, 'l' },
		{ "reset-chip", required_argument, NULL, OPT_RESET_CHIP },
		{ "reset-line", required_argument, NULL, OPT_RESET_LINE },
		{ "dc-chip", required_argument, NULL, OPT_DC_CHIP },
		{ "dc-line", required_argument, NULL, OPT_DC_LINE },
		{ "backlight-chip", required_argument, NULL, OPT_BL_CHIP },
		{ "backlight-line", required_argument, NULL, OPT_BL_LINE },
		{ "no-backlight-control", no_argument, NULL, OPT_NO_BL },
		{ "keep-backlight-on", no_argument, NULL, OPT_KEEP_BL },
		{ "help", no_argument, NULL, '?' },
		{ NULL, 0, NULL, 0 },
	};
	int option;
	unsigned int parsed;

	*options = (struct options) {
		.spi_device = DEFAULT_SPI_DEVICE,
		.speed_hz = DEFAULT_SPEED_HZ,
		.mode = "quadrants",
		.hold_seconds = 10,
		.loops = 10,
		.reset_chip = DEFAULT_RESET_CHIP,
		.reset_line = DEFAULT_RESET_LINE,
		.dc_chip = DEFAULT_DC_CHIP,
		.dc_line = DEFAULT_DC_LINE,
		.backlight_chip = DEFAULT_BL_CHIP,
		.backlight_line = DEFAULT_BL_LINE,
	};

	while ((option = getopt_long(argc, argv, "", long_options, NULL)) != -1) {
		switch (option) {
		case 'm':
			options->mode = optarg;
			break;
		case 's':
			options->spi_device = optarg;
			break;
		case 'f':
			if (parse_unsigned(optarg, &parsed) < 0 || parsed == 0)
				return -1;
			options->speed_hz = parsed;
			break;
		case 'h':
			if (parse_unsigned(optarg, &options->hold_seconds) < 0)
				return -1;
			break;
		case 'l':
			if (parse_unsigned(optarg, &options->loops) < 0 ||
			    options->loops == 0)
				return -1;
			break;
		case OPT_RESET_CHIP:
			options->reset_chip = optarg;
			break;
		case OPT_RESET_LINE:
			if (parse_unsigned(optarg, &options->reset_line) < 0)
				return -1;
			break;
		case OPT_DC_CHIP:
			options->dc_chip = optarg;
			break;
		case OPT_DC_LINE:
			if (parse_unsigned(optarg, &options->dc_line) < 0)
				return -1;
			break;
		case OPT_BL_CHIP:
			options->backlight_chip = optarg;
			break;
		case OPT_BL_LINE:
			if (parse_unsigned(optarg, &options->backlight_line) < 0)
				return -1;
			break;
		case OPT_NO_BL:
			options->no_backlight_control = true;
			break;
		case OPT_KEEP_BL:
			options->keep_backlight = true;
			break;
		default:
			return -1;
		}
	}
	if (optind != argc)
		return -1;
	return 0;
}

int main(int argc, char **argv)
{
	struct options options;
	struct lcd lcd;
	int result = EXIT_FAILURE;

	if (parse_options(argc, argv, &options) < 0) {
		usage(stderr, argv[0]);
		return EXIT_FAILURE;
	}
	signal(SIGINT, signal_handler);
	signal(SIGTERM, signal_handler);

	printf("Opening %s at %u Hz\n", options.spi_device, options.speed_hz);
	if (lcd_open(&lcd, &options) < 0)
		return EXIT_FAILURE;
	if (lcd_initialize(&lcd) < 0)
		goto out;

	if (strcmp(options.mode, "solid") == 0)
		result = run_solid(&lcd, &options);
	else if (strcmp(options.mode, "quadrants") == 0)
		result = run_quadrants(&lcd, &options);
	else if (strcmp(options.mode, "bars") == 0)
		result = run_bars(&lcd, &options);
	else if (strcmp(options.mode, "benchmark") == 0)
		result = run_benchmark(&lcd, &options);
	else {
		fprintf(stderr, "Unknown mode: %s\n", options.mode);
		usage(stderr, argv[0]);
		goto out;
	}
	if (result == 0)
		result = EXIT_SUCCESS;

out:
	lcd_cleanup(&lcd);
	if (result == EXIT_SUCCESS)
		puts("Done");
	return result;
}

