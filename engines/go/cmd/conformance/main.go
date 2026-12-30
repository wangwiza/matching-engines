package main

import (
	"bufio"
	"fmt"
	"os"
	"strconv"
	"strings"

	"github.com/wangwiza/matching-engine-comparison/engines/go/internal/book"
)

func sideName(side book.Side) string {
	if side == book.Buy {
		return "BUY"
	}
	return "SELL"
}

func main() {
	books := make(map[string]*book.Book)
	scanner := bufio.NewScanner(os.Stdin)
	writer := bufio.NewWriter(os.Stdout)
	defer writer.Flush()
	lineNumber := 0

	for scanner.Scan() {
		lineNumber++
		line := strings.TrimSpace(scanner.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		fields := strings.Fields(line)
		var result book.Result
		var symbol string

		switch fields[0] {
		case "N":
			if len(fields) != 7 || (fields[3] != "B" && fields[3] != "S") {
				fmt.Fprintf(os.Stderr, "invalid command on line %d\n", lineNumber)
				os.Exit(1)
			}
			session, err1 := strconv.ParseUint(fields[1], 10, 64)
			id, err2 := strconv.ParseUint(fields[2], 10, 32)
			price, err3 := strconv.ParseUint(fields[4], 10, 32)
			quantity, err4 := strconv.ParseUint(fields[5], 10, 32)
			if err1 != nil || err2 != nil || err3 != nil || err4 != nil {
				fmt.Fprintf(os.Stderr, "invalid number on line %d\n", lineNumber)
				os.Exit(1)
			}
			symbol = fields[6]
			current := books[symbol]
			if current == nil {
				current = book.New()
				books[symbol] = current
			}
			side := book.Buy
			if fields[3] == "S" {
				side = book.Sell
			}
			result = current.Add(book.OrderID(id), side, book.Price(price),
				book.Quantity(quantity), book.SessionID(session))
		case "C":
			if len(fields) != 4 {
				fmt.Fprintf(os.Stderr, "invalid command on line %d\n", lineNumber)
				os.Exit(1)
			}
			session, err1 := strconv.ParseUint(fields[1], 10, 64)
			id, err2 := strconv.ParseUint(fields[2], 10, 32)
			if err1 != nil || err2 != nil {
				fmt.Fprintf(os.Stderr, "invalid number on line %d\n", lineNumber)
				os.Exit(1)
			}
			symbol = fields[3]
			current := books[symbol]
			if current == nil {
				current = book.New()
				books[symbol] = current
			}
			result = current.Cancel(book.OrderID(id), book.SessionID(session))
		default:
			fmt.Fprintf(os.Stderr, "unknown command on line %d\n", lineNumber)
			os.Exit(1)
		}

		fmt.Fprintf(writer, "STATUS %s\n", result.Status)
		for _, event := range result.Events {
			switch event.Type {
			case book.EventAdded:
				fmt.Fprintf(writer, "EVENT ADDED %s %d %d %d %s %d\n", symbol,
					event.OrderID, event.Price, event.Quantity, sideName(event.Side), event.Owner)
			case book.EventExecuted:
				fmt.Fprintf(writer, "EVENT EXECUTED %s %d %d %d %d %d %s %d\n", symbol,
					event.OrderID, event.IncomingID, event.ExecutionID, event.Price,
					event.Quantity, sideName(event.Side), event.Owner)
			case book.EventCancelled:
				fmt.Fprintf(writer, "EVENT CANCELLED %s %d %d %d %s %d\n", symbol,
					event.OrderID, event.Price, event.Quantity, sideName(event.Side), event.Owner)
			}
		}
	}
	if err := scanner.Err(); err != nil {
		fmt.Fprintf(os.Stderr, "read: %v\n", err)
		os.Exit(1)
	}
}
