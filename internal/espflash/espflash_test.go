package espflash

import (
	"bytes"
	"compress/zlib"
	"crypto/md5"
	"encoding/binary"
	"encoding/hex"
	"io"
	"testing"
	"time"
)

func TestSlipRoundTrip(t *testing.T) {
	in := []byte{1, 0xc0, 2, 0xdb, 3, 0xdb, 0xdc}
	f := &frameReader{r: bytes.NewReader(slipEncode(in))}
	got, err := f.next(time.Now().Add(time.Second))
	if err != nil || !bytes.Equal(got, in) {
		t.Fatalf("got %x, %v; want %x", got, err, in)
	}
}

// rom is a bootloader that answers like the ESP32's and keeps what is written to it.
type rom struct {
	out   bytes.Buffer
	pend  []byte
	flash map[int][]byte // begin offset -> decompressed bytes
	cur   int
	zbuf  bytes.Buffer
	size  int
}

func (r *rom) Read(b []byte) (int, error) {
	n, _ := r.out.Read(b)
	if n == 0 {
		return 0, io.EOF
	}
	return n, nil
}

func (r *rom) Write(b []byte) (int, error) {
	r.pend = append(r.pend, b...)
	f := &frameReader{buf: r.pend}
	for {
		fr, err := f.next(time.Now().Add(-time.Second)) // only what is already there
		if err != nil {
			break
		}
		r.handle(fr)
	}
	r.pend = f.buf
	return len(b), nil
}

func (r *rom) handle(fr []byte) {
	op, data := fr[1], fr[8:]
	var body []byte
	switch op {
	case cmdFlashDeflBegin:
		r.cur = int(binary.LittleEndian.Uint32(data[12:]))
		r.size = int(binary.LittleEndian.Uint32(data[0:]))
		r.zbuf.Reset()
	case cmdFlashDeflData:
		n := int(binary.LittleEndian.Uint32(data[0:]))
		r.zbuf.Write(data[16 : 16+n])
	case cmdFlashDeflEnd:
		zr, _ := zlib.NewReader(&r.zbuf)
		d, _ := io.ReadAll(zr)
		r.flash[r.cur] = d
	case cmdFlashMD5:
		off, n := int(binary.LittleEndian.Uint32(data[0:])), int(binary.LittleEndian.Uint32(data[4:]))
		s := md5.Sum(r.flash[off][:n])
		body = []byte(hex.EncodeToString(s[:]))
	}
	resp := append([]byte{1, op, 0, 0, 0, 0, 0, 0}, body...)
	resp = append(resp, 0, 0)
	binary.LittleEndian.PutUint16(resp[2:], uint16(len(body)+2))
	r.out.Write(slipEncode(resp))
}

func TestWritePart(t *testing.T) {
	r := &rom{flash: map[int][]byte{}}
	l := &loader{w: r, f: &frameReader{r: r}}
	data := bytes.Repeat([]byte("firmware "), 3000)
	if err := l.writePart(Part{OffApp, data}, 0, len(data), func(string, float64) {}); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(r.flash[OffApp], data) {
		t.Fatal("the ROM did not receive the image")
	}
}

func TestSplit(t *testing.T) {
	img := make([]byte, OffApp+4096)
	img[OffApp] = 0xe9
	app, err := Split(img, false)
	if err != nil || len(app) != 1 || app[0].Offset != OffApp || app[0].Data[0] != 0xe9 {
		t.Fatalf("app only: %v %v", app, err)
	}
	full, _ := Split(img, true)
	if len(full) != 3 || full[0].Offset != OffBootloader || full[2].Offset != OffApp {
		t.Fatalf("full: %v", full)
	}
	for _, p := range full[:2] { // never the NVS gap at 0x9000..0xE000
		if p.Offset < 0x9000 && p.Offset+len(p.Data) > 0x9000 {
			t.Fatalf("part at %#x covers the NVS", p.Offset)
		}
	}
	if _, err := Split(make([]byte, 100), false); err == nil {
		t.Fatal("a tiny image is not a firmware")
	}
}
