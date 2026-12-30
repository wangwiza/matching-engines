package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"io"
	"net"
	"os"
	"os/signal"
	"sync"
	"sync/atomic"
	"syscall"

	"github.com/wangwiza/matching-engine-comparison/engines/go/internal/book"
	"github.com/wangwiza/matching-engine-comparison/engines/go/internal/engine"
	"github.com/wangwiza/matching-engine-comparison/engines/go/internal/protocol"
)

type server struct {
	listener net.Listener
	engine   *engine.Engine

	mu      sync.Mutex
	closing bool
	conns   map[net.Conn]struct{}
	wg      sync.WaitGroup

	nextSession atomic.Uint64
}

func newServer(listener net.Listener) *server {
	return &server{
		listener: listener,
		engine:   engine.New(),
		conns:    make(map[net.Conn]struct{}),
	}
}

func (s *server) isClosing() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.closing
}

func (s *server) track(conn net.Conn) bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.closing {
		_ = conn.Close()
		return false
	}
	s.conns[conn] = struct{}{}
	s.wg.Add(1)
	return true
}

func (s *server) untrack(conn net.Conn) {
	s.mu.Lock()
	delete(s.conns, conn)
	s.mu.Unlock()
	_ = conn.Close()
	s.wg.Done()
}

func (s *server) shutdown() {
	s.mu.Lock()
	if !s.closing {
		s.closing = true
		_ = s.listener.Close()
		for conn := range s.conns {
			_ = conn.Close()
		}
	}
	s.mu.Unlock()
}

func (s *server) serve() int {
	for {
		conn, err := s.listener.Accept()
		if err != nil {
			if s.isClosing() {
				break
			}
			fmt.Fprintf(os.Stderr, "accept: %v\n", err)
			s.shutdown()
			s.wg.Wait()
			s.engine.Close()
			return 1
		}
		if !s.track(conn) {
			continue
		}
		go s.handleConnection(conn)
	}
	s.wg.Wait()
	s.engine.Close()
	return 0
}

func writeAll(conn net.Conn, data []byte) error {
	for len(data) > 0 {
		written, err := conn.Write(data)
		if err != nil {
			return err
		}
		data = data[written:]
	}
	return nil
}

func (s *server) handleConnection(conn net.Conn) {
	defer s.untrack(conn)
	session := book.SessionID(s.nextSession.Add(1))
	frame := make([]byte, protocol.RequestSize)

	for {
		if _, err := io.ReadFull(conn, frame); err != nil {
			if !errors.Is(err, io.EOF) && !errors.Is(err, io.ErrUnexpectedEOF) && !s.isClosing() {
				fmt.Fprintf(os.Stderr, "read: %v\n", err)
			}
			return
		}
		decoded := protocol.DecodeRequest(frame)
		if !decoded.HeaderOK {
			return
		}

		response := engine.Response{Sequence: decoded.Sequence, Status: book.StatusInvalid}
		if decoded.Valid {
			response = s.engine.Submit(engine.Command{
				Sequence:   decoded.Sequence,
				Kind:       decoded.Request.Type,
				OrderID:    book.OrderID(decoded.Request.OrderID),
				Price:      book.Price(decoded.Request.Price),
				Quantity:   book.Quantity(decoded.Request.Quantity),
				Instrument: decoded.Request.Instrument,
				Owner:      session,
			})
		}

		ack := protocol.EncodeAck(decoded.Sequence, uint8(response.Status))
		if err := writeAll(conn, ack[:]); err != nil {
			return
		}
	}
}

func main() {
	socketPath := flag.String("socket", "", "Unix socket path")
	flag.Parse()
	if *socketPath == "" || flag.NArg() != 0 {
		fmt.Fprintf(os.Stderr, "usage: %s --socket PATH\n", os.Args[0])
		os.Exit(2)
	}

	if err := os.Remove(*socketPath); err != nil && !os.IsNotExist(err) {
		fmt.Fprintf(os.Stderr, "remove socket: %v\n", err)
		os.Exit(1)
	}
	listener, err := net.Listen("unix", *socketPath)
	if err != nil {
		fmt.Fprintf(os.Stderr, "listen: %v\n", err)
		os.Exit(1)
	}
	s := newServer(listener)
	exitCode := s.runWithSignals()
	_ = os.Remove(*socketPath)
	os.Exit(exitCode)
}

func (s *server) runWithSignals() int {
	signals, stopSignals := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stopSignals()
	go func() {
		<-signals.Done()
		s.shutdown()
	}()
	return s.serve()
}
