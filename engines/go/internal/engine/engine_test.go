package engine

import (
	"fmt"
	"sync"
	"testing"

	"github.com/wangwiza/matching-engine-comparison/engines/go/internal/book"
)

func submit(e *Engine, session book.SessionID, kind byte, symbol string, id book.OrderID,
	price book.Price, quantity book.Quantity) Response {
	return e.Submit(Command{
		Sequence: 1, Kind: kind, OrderID: id, Price: price, Quantity: quantity,
		Instrument: symbol, Owner: session,
	})
}

func TestOwnershipAndLifecycle(t *testing.T) {
	e := New()
	defer e.Close()

	if got := submit(e, 7, 'S', "OWN", 1, 100, 10).Status; got != book.StatusOK {
		t.Fatalf("add status = %v", got)
	}
	if got := submit(e, 8, 'C', "OWN", 1, 0, 0).Status; got != book.StatusNotOwner {
		t.Fatalf("wrong-owner cancel status = %v", got)
	}
	if got := submit(e, 7, 'C', "OWN", 1, 0, 0).Status; got != book.StatusCancelled {
		t.Fatalf("cancel status = %v", got)
	}
	if got := submit(e, 7, 'C', "OWN", 1, 0, 0).Status; got != book.StatusNotFound {
		t.Fatalf("second cancel status = %v", got)
	}
}

func TestInstrumentRouting(t *testing.T) {
	e := New()
	defer e.Close()

	if got := submit(e, 1, 'B', "AAA", 1, 100, 10).Status; got != book.StatusOK {
		t.Fatalf("AAA add status = %v", got)
	}
	if got := submit(e, 2, 'S', "BBB", 1, 100, 10).Status; got != book.StatusOK {
		t.Fatalf("BBB add status = %v", got)
	}
	// If the two symbols shared a book, these would have matched and be gone.
	if got := submit(e, 1, 'C', "AAA", 1, 0, 0).Status; got != book.StatusCancelled {
		t.Fatalf("AAA cancel status = %v", got)
	}
	if got := submit(e, 2, 'C', "BBB", 1, 0, 0).Status; got != book.StatusCancelled {
		t.Fatalf("BBB cancel status = %v", got)
	}
}

func TestConcurrentSubmitters(t *testing.T) {
	e := New()
	defer e.Close()

	const goroutines = 8
	const iterations = 300
	var wg sync.WaitGroup
	errs := make(chan error, goroutines*iterations)
	for g := 0; g < goroutines; g++ {
		wg.Add(1)
		go func(g int) {
			defer wg.Done()
			session := book.SessionID(g + 1)
			for i := 0; i < iterations; i++ {
				id := book.OrderID(g*iterations + i + 1)
				kind := byte('B')
				price := book.Price(100 + (i % 5))
				if i%2 == 1 {
					kind = 'S'
				}
				symbol := "HOT"
				if i%7 == 0 {
					symbol = fmt.Sprintf("S%d", i%16)
				}
				if got := submit(e, session, kind, symbol, id, price, book.Quantity(1+i%9)).Status; got != book.StatusOK {
					errs <- fmt.Errorf("add %d status %v", id, got)
					return
				}
				if i%3 == 0 {
					status := submit(e, session, 'C', symbol, id, 0, 0).Status
					if status != book.StatusCancelled && status != book.StatusNotFound {
						errs <- fmt.Errorf("cancel %d status %v", id, status)
						return
					}
				}
			}
		}(g)
	}
	wg.Wait()
	close(errs)
	for err := range errs {
		t.Error(err)
	}
}

func TestCloseIsIdempotentAndSubmitAfterClose(t *testing.T) {
	e := New()
	e.Close()
	e.Close()
	if got := submit(e, 1, 'B', "X", 1, 1, 1).Status; got != book.StatusInvalid {
		t.Fatalf("post-close status = %v", got)
	}
}
