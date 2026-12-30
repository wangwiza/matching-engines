package book

// Book is one instrument's order book. It is not internally synchronized:
// the owner may be an instrument mutex (C++ model) or a single worker
// goroutine (Go model).
type Book struct {
	bids sideBook
	asks sideBook
}

func New() *Book {
	return &Book{bids: newSideBook(), asks: newSideBook()}
}

func (b *Book) Empty() bool {
	return len(b.bids.index)+len(b.asks.index) == 0
}

func (b *Book) Size() int {
	return len(b.bids.index) + len(b.asks.index)
}

func (b *Book) Contains(id OrderID) bool {
	if _, ok := b.bids.index[id]; ok {
		return true
	}
	_, ok := b.asks.index[id]
	return ok
}

func (b *Book) Add(id OrderID, side Side, price Price, quantity Quantity, owner SessionID) Result {
	if quantity == 0 {
		return Result{Status: StatusInvalid}
	}
	if b.Contains(id) {
		return Result{Status: StatusDuplicateID}
	}

	remaining := quantity
	events := make([]Event, 0, 2)
	if side == Buy {
		remaining, events = b.match(&b.asks, Sell, id, side, price, remaining, owner, events)
		if remaining > 0 {
			b.addResting(&b.bids, id, side, price, remaining, owner)
			events = append(events, Event{
				Type: EventAdded, OrderID: id, Price: price, Quantity: remaining,
				Side: side, Owner: owner,
			})
		}
	} else {
		remaining, events = b.match(&b.bids, Buy, id, side, price, remaining, owner, events)
		if remaining > 0 {
			b.addResting(&b.asks, id, side, price, remaining, owner)
			events = append(events, Event{
				Type: EventAdded, OrderID: id, Price: price, Quantity: remaining,
				Side: side, Owner: owner,
			})
		}
	}
	return Result{Status: StatusOK, Events: events}
}

func (b *Book) match(opposite *sideBook, restingSide Side, incomingID OrderID,
	incomingSide Side, limitPrice Price, remaining Quantity, _ SessionID,
	events []Event) (Quantity, []Event) {
	descending := restingSide == Buy
	for remaining > 0 {
		node := opposite.bestLevel(descending)
		if node == nil {
			break
		}
		if incomingSide == Buy && limitPrice < node.price {
			break
		}
		if incomingSide == Sell && limitPrice > node.price {
			break
		}

		front := node.orders.Front()
		resting := front.Value.(*order)
		traded := min(remaining, resting.remaining)

		events = append(events, Event{
			Type:        EventExecuted,
			OrderID:     resting.id,
			IncomingID:  incomingID,
			ExecutionID: resting.executionID,
			Price:       resting.price,
			Quantity:    traded,
			Side:        restingSide,
			Owner:       resting.owner,
		})

		remaining -= traded
		resting.remaining -= traded
		resting.executionID++
		if resting.remaining == 0 {
			opposite.removeFront(node)
		}
	}
	return remaining, events
}

func (b *Book) addResting(side *sideBook, id OrderID, orderSide Side, price Price,
	remaining Quantity, owner SessionID) {
	side.add(&order{
		id: id, price: price, remaining: remaining, owner: owner, executionID: 1,
	})
}

func (b *Book) Cancel(id OrderID, owner SessionID) Result {
	side := &b.bids
	loc, ok := side.lookup(id)
	if !ok {
		side = &b.asks
		loc, ok = side.lookup(id)
	}
	if !ok {
		return Result{Status: StatusNotFound}
	}

	resting := loc.elem.Value.(*order)
	if resting.owner != owner {
		return Result{Status: StatusNotOwner}
	}
	event := Event{
		Type: EventCancelled, OrderID: resting.id, Price: resting.price,
		Quantity: resting.remaining, Side: Buy, Owner: resting.owner,
	}
	if side == &b.asks {
		event.Side = Sell
	}
	side.remove(id)
	return Result{Status: StatusCancelled, Events: []Event{event}}
}

// Validate checks level, FIFO index, and uncrossed-book invariants. It is
// intended for tests, not the hot path.
func (b *Book) Validate() bool {
	if !validateSide(&b.bids) || !validateSide(&b.asks) {
		return false
	}
	bestBid := b.bids.bestLevel(true)
	bestAsk := b.asks.bestLevel(false)
	if bestBid != nil && bestAsk != nil && bestBid.price >= bestAsk.price {
		return false
	}
	return true
}

func validateSide(side *sideBook) bool {
	count := 0
	valid := true

	var walk func(node *level)
	walk = func(node *level) {
		if node == nil || !valid {
			return
		}
		walk(node.left)
		if node.orders == nil || node.orders.Len() == 0 {
			valid = false
			return
		}
		for elem := node.orders.Front(); elem != nil; elem = elem.Next() {
			order := elem.Value.(*order)
			loc, ok := side.index[order.id]
			if !ok || loc.node != node || loc.elem != elem || order.price != node.price ||
				order.remaining == 0 || order.executionID == 0 {
				valid = false
				return
			}
			count++
		}
		walk(node.right)
	}
	walk(side.root)
	if count != len(side.index) {
		return false
	}
	return valid
}
