//go:build cgo || with_purego

package lwip

import (
	"encoding/binary"
	"fmt"
	"os"
	"testing"
	"time"
)

// These paths used to loop while holding the process-wide core lock. Use a
// watchdog so a regression cannot also block cleanup. A process watchdog works
// under explicit QEMU launchers too, where re-executing the guest binary does not.
func guardedLimitTest(t *testing.T, run func()) {
	t.Helper()
	name := t.Name()
	watchdog := time.AfterFunc(30*time.Second, func() {
		fmt.Fprintln(os.Stderr, name+": native core failed to return")
		os.Exit(1)
	})
	defer watchdog.Stop()
	run()
}

func limitUDPPacket(v6 bool, port uint16, payload string) []byte {
	u := udpPacket(1234, []byte(payload))[20:]
	binary.BigEndian.PutUint16(u, port)
	if !v6 {
		return ipPacket(17, u)
	}
	p := make([]byte, 40+len(u))
	p[0], p[6], p[7] = 0x60, 17, 64
	binary.BigEndian.PutUint16(p[4:], uint16(len(u)))
	p[8], p[23], p[24], p[39] = 0xfd, 10, 0xfd, 20
	pseudo := append([]byte(nil), p[8:40]...)
	pseudo = append(pseudo, 0, 0, byte(len(u)>>8), byte(len(u)), 0, 0, 0, 17)
	sum := checksum(append(pseudo, u...))
	if sum == 0 {
		sum = 65535
	}
	binary.BigEndian.PutUint16(u[6:], sum)
	copy(p[40:], u)
	return p
}

func TestUDPConnectionLimitRecovery(t *testing.T) {
	guardedLimitTest(t, func() {
		for _, v6 := range []bool{false, true} {
			accepted := make(chan *Conn, 4)
			s, err := New(Options{MTU: 1500, MaxConnections: 1, Accept: func(c *Conn) { accepted <- c }})
			if err != nil {
				t.Fatal(err)
			}
			t.Cleanup(func() { s.Close() })
			input := func(port uint16, payload string) {
				t.Helper()
				if err := s.Input(limitUDPPacket(v6, port, payload)); err != nil {
					t.Fatal(err)
				}
			}
			take := func() *Conn {
				t.Helper()
				select {
				case c := <-accepted:
					return c
				case <-time.After(time.Second):
					t.Fatal("accept timed out")
					return nil
				}
			}
			read := func(c *Conn, want string) {
				t.Helper()
				c.SetReadDeadline(time.Now().Add(time.Second))
				p := make([]byte, 64)
				n, _, _, err := c.ReadPacket(p)
				if err != nil || string(p[:n]) != want {
					t.Fatalf("read=%q err=%v want=%q", p[:n], err, want)
				}
			}
			input(40000, "first")
			first := take()
			read(first, "first")
			input(40001, "over quota")
			input(40000, "existing flow survives")
			read(first, "existing flow survives")
			core.Lock()
			count := len(s.conns)
			core.Unlock()
			if count != 1 {
				t.Fatalf("accepted past quota: %d", count)
			}
			first.Close()
			input(40001, "after close")
			read(take(), "after close")
			s.Close()
		}
	})
}

func TestStackInterfaceLimitRecovery(t *testing.T) {
	guardedLimitTest(t, func() {
		options := Options{MTU: 1500, Accept: func(c *Conn) { c.Close() }}
		var stacks []*Stack
		t.Cleanup(func() {
			for _, s := range stacks {
				s.Close()
			}
		})
		for i := 0; i < 255; i++ {
			s, err := New(options)
			if err != nil {
				t.Fatalf("create %d: %v", i+1, err)
			}
			stacks = append(stacks, s)
		}
		s, err := New(options)
		if err == nil {
			s.Close()
			t.Fatal("256th netif should be rejected")
		}
		stacks[0].Close()
		s, err = New(options)
		if err != nil {
			t.Fatal("released netif index was not reusable:", err)
		}
		stacks = append(stacks, s)
	})
}
