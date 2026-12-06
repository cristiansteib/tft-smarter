// Package espflash writes firmware to an ESP32 over its USB serial port by speaking the protocol of the chip's ROM
// bootloader (the one esptool uses), so neither esptool nor PlatformIO is needed on the machine.
//
// The ROM bootloader is always there, in a part of the chip nothing here can write, so a flash that fails half way
// leaves a board that can be flashed again. The dev board's auto-reset circuit (DTR -> GPIO0, RTS -> EN) puts it in
// the bootloader, and it is reset into the new firmware at the end. Images go out zlib-compressed and are checked
// against the flash's own MD5 afterwards.
package espflash

import (
	"bytes"
	"compress/zlib"
	"crypto/md5"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"time"

	"go.bug.st/serial"
)

// Offsets of the pieces of the firmware in the flash (the default partition scheme of this project: huge_app.csv
// keeps them where the Arduino core puts them).
const (
	OffBootloader = 0x1000
	OffPartitions = 0x8000
	OffBootApp0   = 0xe000
	OffApp        = 0x10000
)

// Part is an image to write at an offset.
type Part struct {
	Offset int
	Data   []byte
}

// Progress is told what is going on: a phase and how far it is (0..1).
type Progress func(phase string, done float64)

const (
	cmdFlashDeflBegin = 0x10
	cmdFlashDeflData  = 0x11
	cmdFlashDeflEnd   = 0x12
	cmdSync           = 0x08
	cmdSPISetParams   = 0x0b
	cmdSPIAttach      = 0x0d
	cmdChangeBaud     = 0x0f
	cmdFlashMD5       = 0x13

	blockSize   = 0x400  // the ROM's write block
	syncBaud    = 115200 // the ROM starts at this speed
	workBaud    = 460800 // and is moved to this one for the transfer (a CP2102 goes up to 921600)
	flashSize   = 4 << 20
	checksumKey = 0xef
)

// SLIP: frames are delimited by 0xC0; 0xC0 and 0xDB inside are escaped.
func slipEncode(b []byte) []byte {
	out := []byte{0xc0}
	for _, c := range b {
		switch c {
		case 0xc0:
			out = append(out, 0xdb, 0xdc)
		case 0xdb:
			out = append(out, 0xdb, 0xdd)
		default:
			out = append(out, c)
		}
	}
	return append(out, 0xc0)
}

// frameReader cuts a byte stream into SLIP frames.
type frameReader struct {
	r   io.Reader
	buf []byte // bytes read, not yet consumed
}

// next is the next complete frame (unescaped), or an error when none arrives before deadline.
func (f *frameReader) next(deadline time.Time) ([]byte, error) {
	for {
		// a frame is what lies between two 0xC0
		if i := bytes.IndexByte(f.buf, 0xc0); i >= 0 {
			if j := bytes.IndexByte(f.buf[i+1:], 0xc0); j >= 0 {
				raw := f.buf[i+1 : i+1+j]
				f.buf = f.buf[i+1+j:] // keep the closing 0xC0: it may be the next frame's opening one
				if len(raw) == 0 {
					continue
				}
				out := make([]byte, 0, len(raw))
				for k := 0; k < len(raw); k++ {
					if raw[k] == 0xdb && k+1 < len(raw) {
						k++
						if raw[k] == 0xdc {
							out = append(out, 0xc0)
						} else {
							out = append(out, 0xdb)
						}
						continue
					}
					out = append(out, raw[k])
				}
				return out, nil
			}
		}
		if time.Now().After(deadline) {
			return nil, errors.New("no answer from the bootloader")
		}
		b := make([]byte, 4096)
		n, err := f.r.Read(b)
		if err != nil {
			return nil, err
		}
		f.buf = append(f.buf, b[:n]...)
	}
}

// loader is one conversation with the ROM bootloader.
type loader struct {
	w io.Writer
	f *frameReader
	// sl is how many bytes trail an answer's data: the status (2: failed? and which error) and, on the ROM of some
	// chip revisions, two more of no meaning. The answer to sync, which carries no data, says which this one is.
	sl int
}

func (l *loader) statusLen() int {
	if l.sl == 0 {
		return 2
	}
	return l.sl
}

// command sends one request and returns the data of its answer (status bytes checked and removed).
func (l *loader) command(op byte, data []byte, chk uint32, timeout time.Duration) ([]byte, error) {
	req := make([]byte, 8, 8+len(data))
	req[0], req[1] = 0, op
	binary.LittleEndian.PutUint16(req[2:], uint16(len(data)))
	binary.LittleEndian.PutUint32(req[4:], chk)
	req = append(req, data...)
	if _, err := l.w.Write(slipEncode(req)); err != nil {
		return nil, err
	}
	deadline := time.Now().Add(timeout)
	for {
		fr, err := l.f.next(deadline)
		if err != nil {
			return nil, fmt.Errorf("command %#x: %w", op, err)
		}
		if len(fr) < 8 || fr[0] != 1 || fr[1] != op {
			continue // an echo of something else (the ROM answers every sync several times)
		}
		body := fr[8:]
		n := l.statusLen()
		if len(body) < n {
			return nil, fmt.Errorf("command %#x: short answer", op)
		}
		st := body[len(body)-n:]
		if st[0] != 0 {
			return nil, fmt.Errorf("the bootloader refused command %#x (status %#x, error %#x)", op, st[0], st[1])
		}
		return body[:len(body)-n], nil
	}
}

func checksum(b []byte) uint32 {
	c := byte(checksumKey)
	for _, x := range b {
		c ^= x
	}
	return uint32(c)
}

func le(vals ...uint32) []byte {
	b := make([]byte, 4*len(vals))
	for i, v := range vals {
		binary.LittleEndian.PutUint32(b[4*i:], v)
	}
	return b
}

// sync wakes the bootloader up.
func (l *loader) sync() error {
	data := append([]byte{7, 7, 0x12, 0x20}, bytes.Repeat([]byte{0x55}, 32)...)
	var err error
	for i := 0; i < 10; i++ {
		var ans []byte
		if ans, err = l.command(cmdSync, data, 0, 300*time.Millisecond); err == nil {
			if len(ans) == 2 { // the answer to sync is all status: 2 bytes of data left means 4 of status
				l.sl = 4
			}
			// the ROM answers a sync several times: let them all arrive, then start clean
			time.Sleep(100 * time.Millisecond)
			l.f.buf = nil
			return nil
		}
	}
	return err
}

// compress is data as a zlib stream, as the ROM's decompressor wants it.
func compress(data []byte) []byte {
	var b bytes.Buffer
	zw, _ := zlib.NewWriterLevel(&b, zlib.BestCompression)
	zw.Write(data)
	zw.Close()
	return b.Bytes()
}

// writePart writes one image at its offset, compressed, and returns once the flash has it.
func (l *loader) writePart(p Part, base, total int, progress Progress) error {
	z := compress(p.Data)
	blocks := (len(z) + blockSize - 1) / blockSize
	eraseBlocks := (len(p.Data) + blockSize - 1) / blockSize
	// erasing takes a while: about 30 ms per 4 KB sector at worst, with a generous floor
	eraseTimeout := 15*time.Second + time.Duration(len(p.Data)/4096)*60*time.Millisecond
	if _, err := l.command(cmdFlashDeflBegin, le(uint32(eraseBlocks*blockSize), uint32(blocks), blockSize, uint32(p.Offset)), 0, eraseTimeout); err != nil {
		return err
	}
	for seq := 0; seq < blocks; seq++ {
		end := (seq + 1) * blockSize
		if end > len(z) {
			end = len(z)
		}
		blk := z[seq*blockSize : end]
		data := append(le(uint32(len(blk)), uint32(seq), 0, 0), blk...)
		if _, err := l.command(cmdFlashDeflData, data, checksum(blk), 10*time.Second); err != nil {
			return fmt.Errorf("block %d of %d at %#x: %w", seq+1, blocks, p.Offset, err)
		}
		progress("writing", float64(base)/float64(total)+float64(len(p.Data))/float64(total)*float64(seq+1)/float64(blocks))
	}
	if _, err := l.command(cmdFlashDeflEnd, le(1), 0, 10*time.Second); err != nil { // 1: stay in the loader
		return err
	}
	// what is in the flash now: its own MD5 over the range, against ours
	sum := md5.Sum(p.Data)
	got, err := l.command(cmdFlashMD5, le(uint32(p.Offset), uint32(len(p.Data)), 0, 0), 0, 10*time.Second+time.Duration(len(p.Data)/(1<<20))*10*time.Second)
	if err != nil {
		return err
	}
	if len(got) >= 32 { // the ROM answers in hex digits
		got, _ = hex.DecodeString(string(got[:32]))
	}
	if !bytes.Equal(got, sum[:]) {
		return fmt.Errorf("the flash at %#x does not read back as written", p.Offset)
	}
	return nil
}

// Flash resets the board on port into its bootloader, writes the parts, verifies them and resets it into the
// new firmware. Anything between the parts is left alone (the WiFi settings live there).
func Flash(port string, parts []Part, progress Progress) error {
	if progress == nil {
		progress = func(string, float64) {}
	}
	total := 0
	for _, p := range parts {
		if len(p.Data) == 0 || p.Offset+len(p.Data) > flashSize {
			return fmt.Errorf("the image at %#x (%d bytes) does not fit the flash", p.Offset, len(p.Data))
		}
		total += len(p.Data)
	}
	sp, err := serial.Open(port, &serial.Mode{BaudRate: syncBaud})
	if err != nil {
		return err
	}
	defer sp.Close()
	sp.SetReadTimeout(50 * time.Millisecond)
	l := &loader{w: sp, f: &frameReader{r: sp}}

	progress("connecting", 0)
	var cerr error
	for try := 0; try < 4; try++ {
		bootloaderReset(sp)
		sp.ResetInputBuffer()
		l.f.buf = nil
		if cerr = l.sync(); cerr == nil {
			break
		}
	}
	if cerr != nil {
		return fmt.Errorf("the board does not answer in its bootloader (is another program using %s?): %w", port, cerr)
	}
	if _, err := l.command(cmdSPIAttach, le(0, 0), 0, 3*time.Second); err != nil {
		return err
	}
	if _, err := l.command(cmdSPISetParams, le(0, flashSize, 64*1024, 4096, 256, 0xffff), 0, 3*time.Second); err != nil {
		return err
	}
	// faster: the new speed is told at the old one, then both sides move
	if _, err := l.command(cmdChangeBaud, le(workBaud, 0), 0, 3*time.Second); err != nil {
		return err
	}
	if err := sp.SetMode(&serial.Mode{BaudRate: workBaud}); err != nil {
		return err
	}
	time.Sleep(50 * time.Millisecond)
	sp.ResetInputBuffer()
	l.f.buf = nil

	done := 0
	for _, p := range parts {
		if err := l.writePart(p, done, total, progress); err != nil {
			return err
		}
		done += len(p.Data)
	}
	progress("restarting", 1)
	hardReset(sp)
	return nil
}

// bootloaderReset is the dev board's classic reset into the ROM bootloader: EN low and GPIO0 low, then EN released.
func bootloaderReset(p serial.Port) {
	p.SetDTR(false)
	p.SetRTS(true) // EN low
	time.Sleep(100 * time.Millisecond)
	p.SetDTR(true) // GPIO0 low
	p.SetRTS(false)
	time.Sleep(50 * time.Millisecond)
	p.SetDTR(false)
}

// hardReset restarts the board into what is in the flash.
func hardReset(p serial.Port) {
	p.SetDTR(false)
	p.SetRTS(true)
	time.Sleep(100 * time.Millisecond)
	p.SetRTS(false)
}

// Size is a human-readable size of the parts.
func Size(parts []Part) string {
	n := 0
	for _, p := range parts {
		n += len(p.Data)
	}
	return fmt.Sprintf("%d KB", n/1024)
}

// Release image: the whole flash from address 0 as one file (bootloader, partition table, boot_app0 and the
// application at their offsets, 0xFF between), as tools/esp32-image.py builds it. The WiFi settings sit in the gap
// before boot_app0 (the NVS partition); writing the pieces and not the gap keeps them.

// Split cuts a release image into what is worth writing: everything of this firmware, or only the application
// (what an update changes; the bootloader and the partition table stay as they are).
func Split(img []byte, full bool) ([]Part, error) {
	if len(img) > 0 && img[0] == 0xe9 { // an application image (PlatformIO's firmware.bin) is not a whole-flash one
		if full {
			return nil, errors.New("this is an application image, not a whole-flash one: -full needs the release's")
		}
		return []Part{{OffApp, img}}, nil
	}
	if len(img) <= OffApp+1024 {
		return nil, fmt.Errorf("the ESP32 image is %d bytes: too small to be a firmware", len(img))
	}
	parts := []Part{{OffApp, img[OffApp:]}}
	if full {
		parts = []Part{
			{OffBootloader, img[OffBootloader:0x9000]}, // the bootloader and the partition table at 0x8000
			{OffBootApp0, img[OffBootApp0:OffApp]},
			parts[0],
		}
	}
	return parts, nil
}
