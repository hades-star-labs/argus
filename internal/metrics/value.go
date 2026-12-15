package metrics

import (
	"encoding/json"
	"errors"
	"io/fs"
	"math"
	"os"
	"strconv"
	"strings"
	"time"
)

type kind uint8

const (
	absent kind = iota
	whole
	decimal
)

// num is a number that may be absent, and that stays a whole number until it meets a fraction. Anything in a document
// that is not a number reads as absent.
type num struct {
	kind kind
	i    int64
	f    float64
}

func integer[T int | int64](v T) num { return num{whole, int64(v), float64(v)} }
func fraction(v float64) num         { return num{kind: decimal, f: v} }

func flag(v bool) num {
	if v {
		return integer(1)
	}
	return integer(0)
}

func (n num) present() bool { return n.kind != absent }

// set is present and not zero.
func (n num) set() bool { return n.f != 0 }

func (n num) plus(m num) num {
	if n.kind == decimal || m.kind == decimal {
		return fraction(n.f + m.f)
	}
	return integer(n.i + m.i)
}

// or gives n, or zero when it is absent.
func (n num) or0() num {
	if n.kind == absent {
		return integer(0)
	}
	return n
}

// over divides; absent when the divisor is zero or absent.
func (n num) over(m num) num {
	if !m.set() {
		return num{}
	}
	return fraction(n.f / m.f)
}

// String writes a whole number as it is and a fraction to three places. Absent is "None", as the stored series' labels
// have it.
func (n num) String() string {
	switch n.kind {
	case whole:
		return strconv.FormatInt(n.i, 10)
	case decimal:
		rounded, _ := strconv.ParseFloat(strconv.FormatFloat(n.f, 'f', 3, 64), 64)
		text := strconv.FormatFloat(rounded, 'f', -1, 64)
		if !strings.Contains(text, ".") {
			text += ".0"
		}
		return text
	}
	return "None"
}

func (n *num) UnmarshalJSON(data []byte) error {
	*n = num{}
	if len(data) == 0 || data[0] != '-' && (data[0] < '0' || data[0] > '9') {
		return nil
	}
	text := string(data)
	if i, err := strconv.ParseInt(text, 10, 64); err == nil {
		*n = integer(i)
		return nil
	}
	f, err := strconv.ParseFloat(text, 64)
	*n = fraction(f)
	return err
}

// cell is one entry of a mixed row: a number or a text.
type cell struct {
	num
	text string
}

func (c *cell) UnmarshalJSON(data []byte) error {
	*c = cell{}
	if len(data) > 0 && data[0] == '"' {
		return json.Unmarshal(data, &c.text)
	}
	return c.num.UnmarshalJSON(data)
}

// seconds is a time as Unix seconds with its fraction.
func seconds(t time.Time) float64 { return float64(t.UnixNano()) / 1e9 }

func rounded(v float64) num { return integer(int64(math.RoundToEven(v))) }

// tenths rounds to one place.
func tenths(v float64) num {
	f, _ := strconv.ParseFloat(strconv.FormatFloat(v, 'f', 1, 64), 64)
	return fraction(f)
}

// readJSON reads a document the pilot may be rewriting: a read that meets a half-written file is tried again. It gives
// nil when there is no readable file.
func readJSON[T any](path string) *T {
	for range 3 {
		data, err := os.ReadFile(path) //nolint:gosec // paths are found in the recordings folder
		if errors.Is(err, fs.ErrNotExist) {
			return nil
		}
		if err == nil {
			var v *T
			if json.Unmarshal(data, &v) == nil {
				return v
			}
		}
		time.Sleep(100 * time.Millisecond)
	}
	return nil
}
