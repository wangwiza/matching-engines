package protocol

import (
	"encoding/binary"
)

const (
	RequestSize = 32
	AckSize     = 12
	Version     = 1
)

type Request struct {
	Sequence   uint32
	Type       byte
	OrderID    uint32
	Price      uint32
	Quantity   uint32
	Instrument string
}

type DecodedRequest struct {
	HeaderOK bool
	Valid    bool
	Sequence uint32
	Request  Request
}

func DecodeRequest(frame []byte) DecodedRequest {
	var decoded DecodedRequest
	if len(frame) != RequestSize {
		return decoded
	}
	if string(frame[0:4]) != "MENG" || frame[4] != Version {
		return decoded
	}
	decoded.HeaderOK = true
	decoded.Sequence = binary.LittleEndian.Uint32(frame[8:12])
	decoded.Request = Request{
		Sequence: decoded.Sequence,
		Type:     frame[5],
		OrderID:  binary.LittleEndian.Uint32(frame[12:16]),
		Price:    binary.LittleEndian.Uint32(frame[16:20]),
		Quantity: binary.LittleEndian.Uint32(frame[20:24]),
	}

	reservedZero := binary.LittleEndian.Uint16(frame[6:8]) == 0
	instrument, instrumentOK := decodeInstrument(frame[24:32])

	typeOK := decoded.Request.Type == 'B' || decoded.Request.Type == 'S' || decoded.Request.Type == 'C'
	var fieldsOK bool
	switch decoded.Request.Type {
	case 'B', 'S':
		fieldsOK = decoded.Request.Quantity > 0
	case 'C':
		fieldsOK = decoded.Request.Price == 0 && decoded.Request.Quantity == 0
	}
	if instrumentOK {
		decoded.Request.Instrument = instrument
	}
	decoded.Valid = reservedZero && instrumentOK && typeOK && fieldsOK
	return decoded
}

func decodeInstrument(field []byte) (string, bool) {
	length := 0
	sawNUL := false
	for _, b := range field {
		if b == 0 {
			sawNUL = true
			continue
		}
		if sawNUL || b < 0x21 || b > 0x7e {
			return "", false
		}
		length++
	}
	if length == 0 {
		return "", false
	}
	return string(field[:length]), true
}

func EncodeAck(sequence uint32, status uint8) [AckSize]byte {
	var ack [AckSize]byte
	copy(ack[0:4], "MACK")
	ack[4] = Version
	ack[5] = status
	binary.LittleEndian.PutUint32(ack[8:12], sequence)
	return ack
}
