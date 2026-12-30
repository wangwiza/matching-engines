package book

type OrderID uint32
type Price uint32
type Quantity uint32
type SessionID uint64
type ExecutionID uint32

type Side uint8

const (
	Buy Side = iota
	Sell
)

func (s Side) String() string {
	if s == Buy {
		return "BUY"
	}
	return "SELL"
}

type Status uint8

const (
	StatusOK Status = iota
	StatusCancelled
	StatusNotFound
	StatusNotOwner
	StatusDuplicateID
	StatusInvalid
)

func (s Status) String() string {
	switch s {
	case StatusOK:
		return "OK"
	case StatusCancelled:
		return "CANCELLED"
	case StatusNotFound:
		return "NOT_FOUND"
	case StatusNotOwner:
		return "NOT_OWNER"
	case StatusDuplicateID:
		return "DUPLICATE_ID"
	case StatusInvalid:
		return "INVALID"
	default:
		return "UNKNOWN"
	}
}

type EventType uint8

const (
	EventAdded EventType = iota
	EventExecuted
	EventCancelled
)

func (t EventType) String() string {
	switch t {
	case EventAdded:
		return "ADDED"
	case EventExecuted:
		return "EXECUTED"
	case EventCancelled:
		return "CANCELLED"
	default:
		return "UNKNOWN"
	}
}

type Event struct {
	Type        EventType
	OrderID     OrderID
	IncomingID  OrderID
	ExecutionID ExecutionID
	Price       Price
	Quantity    Quantity
	Side        Side
	Owner       SessionID
}

type Result struct {
	Status Status
	Events []Event
}
