package engine

import (
	"sync"

	"github.com/wangwiza/matching-engine-comparison/engines/go/internal/book"
)

const queueSize = 1000

type Command struct {
	Sequence   uint32
	Kind       byte
	OrderID    book.OrderID
	Price      book.Price
	Quantity   book.Quantity
	Instrument string
	Owner      book.SessionID
}

type Response struct {
	Sequence uint32
	Status   book.Status
}

type request struct {
	command Command
	reply   chan Response
}

type worker struct {
	queue chan *request
	book  *book.Book
}

// Engine is the message-passing model: one dispatcher goroutine routes
// commands through per-instrument channels to workers that exclusively own
// their books.
type Engine struct {
	commands chan *request
	stop     chan struct{}
	done     chan struct{}
	once     sync.Once

	workers  map[string]*worker // owned by dispatch
	workerWG sync.WaitGroup
}

func New() *Engine {
	engine := &Engine{
		commands: make(chan *request),
		stop:     make(chan struct{}),
		done:     make(chan struct{}),
		workers:  make(map[string]*worker),
	}
	go engine.dispatch()
	return engine
}

func (e *Engine) Submit(command Command) Response {
	req := &request{command: command, reply: make(chan Response, 1)}
	select {
	case e.commands <- req:
	case <-e.stop:
		return Response{Sequence: command.Sequence, Status: book.StatusInvalid}
	}
	return <-req.reply
}

func (e *Engine) Close() {
	e.once.Do(func() {
		close(e.stop)
		<-e.done
	})
}

func (e *Engine) dispatch() {
	defer close(e.done)
	defer func() {
		for _, current := range e.workers {
			close(current.queue)
		}
		e.workerWG.Wait()
	}()

	for {
		select {
		case req := <-e.commands:
			current := e.workers[req.command.Instrument]
			if current == nil {
				current = e.newWorker()
				e.workers[req.command.Instrument] = current
			}
			select {
			case current.queue <- req:
			case <-e.stop:
				req.reply <- Response{Sequence: req.command.Sequence, Status: book.StatusInvalid}
				return
			}
		case <-e.stop:
			return
		}
	}
}

func (e *Engine) newWorker() *worker {
	current := &worker{
		queue: make(chan *request, queueSize),
		book:  book.New(),
	}
	e.workerWG.Add(1)
	go func() {
		defer e.workerWG.Done()
		for req := range current.queue {
			req.reply <- current.handle(req.command)
		}
	}()
	return current
}

func (w *worker) handle(command Command) Response {
	response := Response{Sequence: command.Sequence}
	switch command.Kind {
	case 'B':
		response.Status = w.book.Add(command.OrderID, book.Buy, command.Price,
			command.Quantity, command.Owner).Status
	case 'S':
		response.Status = w.book.Add(command.OrderID, book.Sell, command.Price,
			command.Quantity, command.Owner).Status
	case 'C':
		response.Status = w.book.Cancel(command.OrderID, command.Owner).Status
	default:
		response.Status = book.StatusInvalid
	}
	return response
}
