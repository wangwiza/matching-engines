package protocol

import (
	"encoding/binary"
	"testing"
)

func makeFrame(kind byte, seq, id, price, quantity uint32, instrument string) []byte {
	frame := make([]byte, RequestSize)
	copy(frame[0:4], "MENG")
	frame[4] = Version
	frame[5] = kind
	binary.LittleEndian.PutUint32(frame[8:12], seq)
	binary.LittleEndian.PutUint32(frame[12:16], id)
	binary.LittleEndian.PutUint32(frame[16:20], price)
	binary.LittleEndian.PutUint32(frame[20:24], quantity)
	copy(frame[24:32], instrument)
	return frame
}

func TestDecodeValidNewOrder(t *testing.T) {
	decoded := DecodeRequest(makeFrame('B', 42, 9, 100, 5, "GOOG"))
	if !decoded.HeaderOK || !decoded.Valid {
		t.Fatalf("valid frame rejected: %+v", decoded)
	}
	req := decoded.Request
	if decoded.Sequence != 42 || req.Sequence != 42 || req.Type != 'B' ||
		req.OrderID != 9 || req.Price != 100 || req.Quantity != 5 || req.Instrument != "GOOG" {
		t.Fatalf("unexpected decode: %+v", decoded)
	}
}

func TestDecodeValidCancelWithFullWidthInstrument(t *testing.T) {
	decoded := DecodeRequest(makeFrame('C', 7, 3, 0, 0, "ABCDEFGH"))
	if !decoded.Valid || decoded.Request.Instrument != "ABCDEFGH" {
		t.Fatalf("valid cancel rejected: %+v", decoded)
	}
}

func TestDecodeRejectsBadHeader(t *testing.T) {
	badMagic := makeFrame('B', 1, 1, 1, 1, "X")
	badMagic[0] = 'X'
	if decoded := DecodeRequest(badMagic); decoded.HeaderOK || decoded.Valid {
		t.Fatalf("bad magic accepted: %+v", decoded)
	}
	badVersion := makeFrame('B', 1, 1, 1, 1, "X")
	badVersion[4] = 2
	if decoded := DecodeRequest(badVersion); decoded.HeaderOK || decoded.Valid {
		t.Fatalf("bad version accepted: %+v", decoded)
	}
}

func TestDecodeInvalidFields(t *testing.T) {
	cases := []struct {
		name  string
		frame func() []byte
	}{
		{"reserved", func() []byte {
			frame := makeFrame('B', 1, 1, 1, 1, "X")
			frame[6] = 1
			return frame
		}},
		{"type", func() []byte { return makeFrame('X', 1, 1, 1, 1, "X") }},
		{"zero quantity", func() []byte { return makeFrame('B', 1, 1, 1, 0, "X") }},
		{"cancel price", func() []byte { return makeFrame('C', 1, 1, 1, 0, "X") }},
		{"cancel quantity", func() []byte { return makeFrame('C', 1, 1, 0, 1, "X") }},
		{"empty instrument", func() []byte { return makeFrame('B', 1, 1, 1, 1, "") }},
		{"non-printable", func() []byte { return makeFrame('B', 1, 1, 1, 1, "A\x01") }},
		{"after nul", func() []byte {
			frame := makeFrame('B', 1, 1, 1, 1, "A")
			frame[26] = 'B'
			return frame
		}},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			decoded := DecodeRequest(tc.frame())
			if !decoded.HeaderOK || decoded.Valid {
				t.Fatalf("invalid frame result: %+v", decoded)
			}
		})
	}
}

func TestEncodeAck(t *testing.T) {
	ack := EncodeAck(0x11223344, 5)
	if string(ack[0:4]) != "MACK" || ack[4] != Version || ack[5] != 5 {
		t.Fatalf("unexpected ack header: %v", ack)
	}
	if binary.LittleEndian.Uint16(ack[6:8]) != 0 {
		t.Fatalf("reserved bytes not zero: %v", ack)
	}
	if got := binary.LittleEndian.Uint32(ack[8:12]); got != 0x11223344 {
		t.Fatalf("sequence = %x", got)
	}
}
