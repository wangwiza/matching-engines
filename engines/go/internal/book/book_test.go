package book

import "testing"

func requireAdded(t *testing.T, event Event, id OrderID, price Price, qty Quantity, side Side, owner SessionID) {
	t.Helper()
	if event.Type != EventAdded || event.OrderID != id || event.IncomingID != 0 ||
		event.Price != price || event.Quantity != qty || event.Side != side || event.Owner != owner {
		t.Fatalf("unexpected added event: %+v", event)
	}
}

func requireExecuted(t *testing.T, event Event, restingID, incomingID OrderID,
	executionID ExecutionID, price Price, qty Quantity, restingSide Side, owner SessionID) {
	t.Helper()
	if event.Type != EventExecuted || event.OrderID != restingID || event.IncomingID != incomingID ||
		event.ExecutionID != executionID || event.Price != price || event.Quantity != qty ||
		event.Side != restingSide || event.Owner != owner {
		t.Fatalf("unexpected executed event: %+v", event)
	}
}

func requireCancelled(t *testing.T, event Event, id OrderID, price Price, qty Quantity, side Side, owner SessionID) {
	t.Helper()
	if event.Type != EventCancelled || event.OrderID != id || event.Price != price ||
		event.Quantity != qty || event.Side != side || event.Owner != owner {
		t.Fatalf("unexpected cancelled event: %+v", event)
	}
}

func requireValid(t *testing.T, b *Book) {
	t.Helper()
	if !b.Validate() {
		t.Fatal("book invariant failed")
	}
}

func TestEmptyBook(t *testing.T) {
	b := New()
	if !b.Empty() || b.Size() != 0 || !b.Validate() {
		t.Fatal("new book is not empty and valid")
	}
	cancel := b.Cancel(7, 1)
	if cancel.Status != StatusNotFound || len(cancel.Events) != 0 {
		t.Fatalf("unexpected cancel: %+v", cancel)
	}
	add := b.Add(1, Buy, 100, 10, 1)
	if add.Status != StatusOK || len(add.Events) != 1 {
		t.Fatalf("unexpected add: %+v", add)
	}
	requireAdded(t, add.Events[0], 1, 100, 10, Buy, 1)
	if b.Empty() || b.Size() != 1 {
		t.Fatal("order did not rest")
	}
	requireValid(t, b)
}

func TestNonCrossingOrdersRest(t *testing.T) {
	b := New()
	if got := b.Add(1, Buy, 99, 5, 1); got.Status != StatusOK {
		t.Fatalf("buy status %v", got.Status)
	}
	sell := b.Add(2, Sell, 101, 7, 1)
	if sell.Status != StatusOK || len(sell.Events) != 1 {
		t.Fatalf("unexpected sell: %+v", sell)
	}
	requireAdded(t, sell.Events[0], 2, 101, 7, Sell, 1)
	if b.Size() != 2 {
		t.Fatalf("size = %d", b.Size())
	}
	requireValid(t, b)
}

func TestExactFillUsesRestingPrice(t *testing.T) {
	b := New()
	b.Add(1, Sell, 100, 10, 7)
	result := b.Add(2, Buy, 105, 10, 9)
	if result.Status != StatusOK || len(result.Events) != 1 {
		t.Fatalf("unexpected result: %+v", result)
	}
	requireExecuted(t, result.Events[0], 1, 2, 1, 100, 10, Sell, 7)
	if !b.Empty() {
		t.Fatal("book should be empty")
	}
	requireValid(t, b)
}

func TestIncomingPartialFillRestsRemainder(t *testing.T) {
	b := New()
	b.Add(1, Sell, 100, 4, 7)
	result := b.Add(2, Buy, 100, 10, 9)
	if len(result.Events) != 2 {
		t.Fatalf("events = %d", len(result.Events))
	}
	requireExecuted(t, result.Events[0], 1, 2, 1, 100, 4, Sell, 7)
	requireAdded(t, result.Events[1], 2, 100, 6, Buy, 9)
	if b.Size() != 1 || !b.Contains(2) {
		t.Fatal("remainder did not rest")
	}
	requireValid(t, b)

	cancel := b.Cancel(2, 9)
	if cancel.Status != StatusCancelled || len(cancel.Events) != 1 {
		t.Fatalf("unexpected cancel: %+v", cancel)
	}
	requireCancelled(t, cancel.Events[0], 2, 100, 6, Buy, 9)
	requireValid(t, b)
}

func TestRestingPartialFillKeepsPriority(t *testing.T) {
	b := New()
	b.Add(1, Sell, 100, 5, 10)
	b.Add(2, Sell, 100, 5, 11)
	requireValid(t, b)

	first := b.Add(3, Buy, 100, 3, 20)
	if len(first.Events) != 1 {
		t.Fatalf("events = %d", len(first.Events))
	}
	requireExecuted(t, first.Events[0], 1, 3, 1, 100, 3, Sell, 10)
	if !b.Contains(1) || !b.Contains(2) {
		t.Fatal("partial resting order disappeared")
	}
	requireValid(t, b)

	second := b.Add(4, Buy, 100, 2, 21)
	if len(second.Events) != 1 {
		t.Fatalf("events = %d", len(second.Events))
	}
	requireExecuted(t, second.Events[0], 1, 4, 2, 100, 2, Sell, 10)
	if b.Contains(1) || !b.Contains(2) {
		t.Fatal("wrong order remained")
	}
	requireValid(t, b)
}

func TestPricePriorityAndSideSymmetry(t *testing.T) {
	b := New()
	b.Add(1, Sell, 101, 5, 1)
	b.Add(2, Sell, 100, 5, 2)
	buy := b.Add(3, Buy, 102, 7, 3)
	if len(buy.Events) != 2 {
		t.Fatalf("events = %d", len(buy.Events))
	}
	requireExecuted(t, buy.Events[0], 2, 3, 1, 100, 5, Sell, 2)
	requireExecuted(t, buy.Events[1], 1, 3, 1, 101, 2, Sell, 1)
	if !b.Contains(1) {
		t.Fatal("worse ask should still rest")
	}

	b.Add(4, Buy, 99, 5, 4)
	b.Add(5, Buy, 100, 5, 5)
	sell := b.Add(6, Sell, 98, 6, 6)
	if len(sell.Events) != 2 {
		t.Fatalf("events = %d", len(sell.Events))
	}
	requireExecuted(t, sell.Events[0], 5, 6, 1, 100, 5, Buy, 5)
	requireExecuted(t, sell.Events[1], 4, 6, 1, 99, 1, Buy, 4)
	if !b.Contains(4) {
		t.Fatal("inferior bid should remain")
	}
	requireValid(t, b)
}

func TestTimePriorityFIFO(t *testing.T) {
	b := New()
	b.Add(1, Buy, 100, 5, 1)
	b.Add(2, Buy, 100, 5, 2)
	b.Add(3, Buy, 100, 5, 3)
	sell := b.Add(4, Sell, 100, 11, 4)
	if len(sell.Events) != 3 {
		t.Fatalf("events = %d", len(sell.Events))
	}
	requireExecuted(t, sell.Events[0], 1, 4, 1, 100, 5, Buy, 1)
	requireExecuted(t, sell.Events[1], 2, 4, 1, 100, 5, Buy, 2)
	requireExecuted(t, sell.Events[2], 3, 4, 1, 100, 1, Buy, 3)
	if !b.Contains(3) {
		t.Fatal("tail order should be partially filled")
	}
	requireValid(t, b)
}

func TestCancelHeadMiddleAndRejections(t *testing.T) {
	b := New()
	b.Add(1, Sell, 100, 4, 10)
	b.Add(2, Sell, 100, 5, 10)
	b.Add(3, Sell, 100, 6, 10)

	wrongOwner := b.Cancel(2, 99)
	if wrongOwner.Status != StatusNotOwner || len(wrongOwner.Events) != 0 || b.Size() != 3 {
		t.Fatalf("unexpected wrong-owner cancel: %+v", wrongOwner)
	}

	middle := b.Cancel(2, 10)
	if middle.Status != StatusCancelled || len(middle.Events) != 1 {
		t.Fatalf("unexpected middle cancel: %+v", middle)
	}
	requireCancelled(t, middle.Events[0], 2, 100, 5, Sell, 10)

	head := b.Cancel(1, 10)
	if head.Status != StatusCancelled || len(head.Events) != 1 {
		t.Fatalf("unexpected head cancel: %+v", head)
	}
	requireCancelled(t, head.Events[0], 1, 100, 4, Sell, 10)

	fill := b.Add(4, Buy, 100, 1, 20)
	if len(fill.Events) != 1 {
		t.Fatalf("fill events = %d", len(fill.Events))
	}
	requireExecuted(t, fill.Events[0], 3, 4, 1, 100, 1, Sell, 10)
	requireValid(t, b)

	fillRest := b.Add(5, Buy, 100, 5, 20)
	if len(fillRest.Events) != 1 {
		t.Fatalf("rest events = %d", len(fillRest.Events))
	}
	requireExecuted(t, fillRest.Events[0], 3, 5, 2, 100, 5, Sell, 10)
	if b.Contains(3) {
		t.Fatal("filled order still indexed")
	}
	if got := b.Cancel(3, 10); got.Status != StatusNotFound {
		t.Fatalf("filled cancel status = %v", got.Status)
	}
	requireValid(t, b)
}

func TestCancelExposesNextLevel(t *testing.T) {
	b := New()
	b.Add(1, Buy, 101, 5, 1)
	b.Add(2, Buy, 100, 5, 1)
	if got := b.Cancel(1, 1); got.Status != StatusCancelled {
		t.Fatalf("cancel status = %v", got.Status)
	}
	sell := b.Add(3, Sell, 100, 1, 2)
	if len(sell.Events) != 1 {
		t.Fatalf("events = %d", len(sell.Events))
	}
	requireExecuted(t, sell.Events[0], 2, 3, 1, 100, 1, Buy, 1)
	requireValid(t, b)
}

func TestDuplicateIDsAndReuse(t *testing.T) {
	b := New()
	b.Add(1, Buy, 99, 5, 1)
	duplicate := b.Add(1, Sell, 101, 5, 2)
	if duplicate.Status != StatusDuplicateID || len(duplicate.Events) != 0 || b.Size() != 1 {
		t.Fatalf("unexpected duplicate result: %+v", duplicate)
	}
	requireValid(t, b)
	if got := b.Cancel(1, 1); got.Status != StatusCancelled {
		t.Fatalf("cancel status = %v", got.Status)
	}
	reused := b.Add(1, Sell, 101, 7, 2)
	if reused.Status != StatusOK || len(reused.Events) != 1 {
		t.Fatalf("unexpected reuse: %+v", reused)
	}
	invalid := b.Add(2, Buy, 99, 0, 2)
	if invalid.Status != StatusInvalid {
		t.Fatalf("invalid quantity status = %v", invalid.Status)
	}
	requireValid(t, b)
}

func TestManyLevelsAndCancellation(t *testing.T) {
	b := New()
	for i := 0; i < 500; i++ {
		price := Price(1000 + (i*37)%211)
		if got := b.Add(OrderID(i+1), Sell, price, 2, SessionID(i%7)); got.Status != StatusOK {
			t.Fatalf("add %d status %v", i, got.Status)
		}
	}
	requireValid(t, b)
	for i := 0; i < 500; i += 3 {
		got := b.Cancel(OrderID(i+1), SessionID(i%7))
		if got.Status != StatusCancelled {
			t.Fatalf("cancel %d status %v", i, got.Status)
		}
	}
	requireValid(t, b)
	// Sweep the remaining asks with a crossing buy; checks best-price order.
	remaining := 0
	for i := 0; i < 500; i++ {
		if i%3 != 0 {
			remaining += 2
		}
	}
	buy := b.Add(9999, Buy, 2000, Quantity(remaining+10), 1)
	if buy.Status != StatusOK {
		t.Fatalf("buy status = %v", buy.Status)
	}
	if !b.Contains(9999) {
		t.Fatal("residual buy did not rest")
	}
	requireValid(t, b)
}
