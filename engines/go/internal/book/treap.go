package book

import "container/list"

type order struct {
	id          OrderID
	price       Price
	remaining   Quantity
	owner       SessionID
	executionID ExecutionID
}

type location struct {
	node *level
	elem *list.Element
}

// level is one price point and its FIFO queue in a treap ordered by price.
type level struct {
	price    Price
	priority uint64
	orders   *list.List
	left     *level
	right    *level
}

type sideBook struct {
	root  *level
	index map[OrderID]location
}

func newSideBook() sideBook {
	return sideBook{index: make(map[OrderID]location)}
}

func splitmix64(x uint64) uint64 {
	x += 0x9e3779b97f4a7c15
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9
	x = (x ^ (x >> 27)) * 0x94d049bb133111eb
	return x ^ (x >> 31)
}

func levelPriority(price Price) uint64 {
	return splitmix64(uint64(price) + 0x5bd1e995)
}

func newLevel(price Price) *level {
	return &level{
		price:    price,
		priority: levelPriority(price),
		orders:   list.New(),
	}
}

func rotateRight(node *level) *level {
	child := node.left
	node.left = child.right
	child.right = node
	return child
}

func rotateLeft(node *level) *level {
	child := node.right
	node.right = child.left
	child.left = node
	return child
}

func insertLevel(node, inserted *level) *level {
	if node == nil {
		return inserted
	}
	if inserted.price < node.price {
		node.left = insertLevel(node.left, inserted)
		if node.left.priority > node.priority {
			node = rotateRight(node)
		}
	} else if inserted.price > node.price {
		node.right = insertLevel(node.right, inserted)
		if node.right.priority > node.priority {
			node = rotateLeft(node)
		}
	}
	return node
}

func mergeLevels(left, right *level) *level {
	if left == nil {
		return right
	}
	if right == nil {
		return left
	}
	if left.priority > right.priority {
		left.right = mergeLevels(left.right, right)
		return left
	}
	right.left = mergeLevels(left, right.left)
	return right
}

func deleteLevel(node *level, price Price) *level {
	if node == nil {
		return nil
	}
	if price < node.price {
		node.left = deleteLevel(node.left, price)
		return node
	}
	if price > node.price {
		node.right = deleteLevel(node.right, price)
		return node
	}
	return mergeLevels(node.left, node.right)
}

func findLevel(node *level, price Price) *level {
	for node != nil {
		if price < node.price {
			node = node.left
		} else if price > node.price {
			node = node.right
		} else {
			return node
		}
	}
	return nil
}

// bestLevel returns the highest price for bids (descending) or the lowest
// price for asks.
func (s *sideBook) bestLevel(descending bool) *level {
	node := s.root
	if node == nil {
		return nil
	}
	for {
		if descending {
			if node.right == nil {
				return node
			}
			node = node.right
		} else {
			if node.left == nil {
				return node
			}
			node = node.left
		}
	}
}

func (s *sideBook) add(order *order) {
	node := findLevel(s.root, order.price)
	if node == nil {
		node = newLevel(order.price)
		s.root = insertLevel(s.root, node)
	}
	elem := node.orders.PushBack(order)
	s.index[order.id] = location{node: node, elem: elem}
}

func (s *sideBook) lookup(id OrderID) (location, bool) {
	loc, ok := s.index[id]
	return loc, ok
}

func (s *sideBook) remove(id OrderID) (*order, bool) {
	loc, ok := s.index[id]
	if !ok {
		return nil, false
	}
	order := loc.elem.Value.(*order)
	loc.node.orders.Remove(loc.elem)
	delete(s.index, id)
	if loc.node.orders.Len() == 0 {
		s.root = deleteLevel(s.root, loc.node.price)
	}
	return order, true
}

func (s *sideBook) removeFront(node *level) *order {
	elem := node.orders.Front()
	order := elem.Value.(*order)
	loc := s.index[order.id]
	loc.node.orders.Remove(loc.elem)
	delete(s.index, order.id)
	if loc.node.orders.Len() == 0 {
		s.root = deleteLevel(s.root, loc.node.price)
	}
	return order
}
