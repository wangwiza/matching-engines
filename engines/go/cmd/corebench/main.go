package main

import (
	"encoding/binary"
	"flag"
	"fmt"
	"os"
	"time"

	"github.com/wangwiza/matching-engine-comparison/engines/go/internal/book"
)

type decoded struct {
	book     *book.Book
	kind     byte
	id       uint32
	price    uint32
	quantity uint32
}

func main() {
	tracePath := flag.String("trace", "", "binary trace file")
	outputPath := flag.String("output", "", "JSON output file (default stdout)")
	flag.Parse()
	if *tracePath == "" || flag.NArg() != 0 {
		fmt.Fprintf(os.Stderr, "usage: %s --trace FILE [--output FILE]\n", os.Args[0])
		os.Exit(2)
	}
	data, err := os.ReadFile(*tracePath)
	if err != nil {
		fmt.Fprintf(os.Stderr, "read trace: %v\n", err)
		os.Exit(1)
	}
	if len(data) == 0 || len(data)%32 != 0 {
		fmt.Fprintln(os.Stderr, "trace file is empty or not a multiple of 32 bytes")
		os.Exit(1)
	}

	count := len(data) / 32
	books := make(map[string]*book.Book)
	commands := make([]decoded, 0, count)
	for i := 0; i < count; i++ {
		frame := data[i*32 : (i+1)*32]
		length := 0
		for length < 8 && frame[24+length] != 0 {
			length++
		}
		symbol := string(frame[24 : 24+length])
		current := books[symbol]
		if current == nil {
			current = book.New()
			books[symbol] = current
		}
		commands = append(commands, decoded{
			book:     current,
			kind:     frame[5],
			id:       binary.LittleEndian.Uint32(frame[12:16]),
			price:    binary.LittleEndian.Uint32(frame[16:20]),
			quantity: binary.LittleEndian.Uint32(frame[20:24]),
		})
	}

	accepted := 0
	start := time.Now()
	for _, command := range commands {
		switch command.kind {
		case 'B':
			result := command.book.Add(book.OrderID(command.id), book.Buy,
				book.Price(command.price), book.Quantity(command.quantity), 1)
			if result.Status == book.StatusOK {
				accepted++
			}
		case 'S':
			result := command.book.Add(book.OrderID(command.id), book.Sell,
				book.Price(command.price), book.Quantity(command.quantity), 1)
			if result.Status == book.StatusOK {
				accepted++
			}
		case 'C':
			_ = command.book.Cancel(book.OrderID(command.id), 1)
		}
	}
	elapsed := time.Since(start).Nanoseconds()
	nsPerOp := float64(elapsed) / float64(len(commands))
	opsPerSecond := 1e9 / nsPerOp

	output := os.Stdout
	if *outputPath != "" {
		file, err := os.Create(*outputPath)
		if err != nil {
			fmt.Fprintf(os.Stderr, "create output: %v\n", err)
			os.Exit(1)
		}
		defer file.Close()
		output = file
	}
	fmt.Fprintf(output, "{\n")
	fmt.Fprintf(output, "  \"trace_ops\": %d,\n", len(commands))
	fmt.Fprintf(output, "  \"elapsed_ns\": %d,\n", elapsed)
	fmt.Fprintf(output, "  \"ns_per_op\": %.3f,\n", nsPerOp)
	fmt.Fprintf(output, "  \"ops_per_s\": %.3f,\n", opsPerSecond)
	fmt.Fprintf(output, "  \"accepted_new_orders\": %d\n", accepted)
	fmt.Fprintf(output, "}\n")
}
