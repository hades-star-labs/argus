// Package metrics turns the pilot's recordings and live files into Prometheus metrics: the exporter serves them as they
// are now, and the backfill writes them to VictoriaMetrics at the times they were recorded.
package metrics

import (
	"fmt"
	"strings"
)

type family struct {
	help, kind string
	samples    []string
}

// exposition is Prometheus text, each family's HELP and TYPE written once before its samples.
type exposition struct {
	families map[string]*family
	order    []string
}

func newExposition() *exposition { return &exposition{families: map[string]*family{}} }

// gauge adds a sample; labels are name, value, name, value. An absent value adds nothing.
func (e *exposition) gauge(name, help string, value num, labels ...string) {
	e.add("gauge", name, help, value, labels)
}

func (e *exposition) counter(name, help string, value num, labels ...string) {
	e.add("counter", name, help, value, labels)
}

var escaper = strings.NewReplacer(`\`, `\\`, `"`, `\"`, "\n", `\n`)

func (e *exposition) add(kind, name, help string, value num, labels []string) {
	if !value.present() {
		return
	}
	f := e.families[name]
	if f == nil {
		f = &family{help: help, kind: kind}
		e.families[name] = f
		e.order = append(e.order, name)
	}
	var b strings.Builder
	b.WriteString(name)
	for i := 0; i+1 < len(labels); i += 2 {
		if i == 0 {
			b.WriteByte('{')
		} else {
			b.WriteByte(',')
		}
		b.WriteString(labels[i])
		b.WriteString(`="`)
		_, _ = escaper.WriteString(&b, labels[i+1])
		b.WriteByte('"')
	}
	if len(labels) > 0 {
		b.WriteByte('}')
	}
	b.WriteByte(' ')
	b.WriteString(value.String())
	f.samples = append(f.samples, b.String())
}

func (e *exposition) text() string {
	var b strings.Builder
	for _, name := range e.order {
		f := e.families[name]
		fmt.Fprintf(&b, "# HELP %s %s\n# TYPE %s %s\n", name, f.help, name, f.kind)
		for _, sample := range f.samples {
			b.WriteString(sample)
			b.WriteByte('\n')
		}
	}
	return b.String()
}

// samples lists the sample lines alone.
func (e *exposition) samples() []string {
	var all []string
	for _, name := range e.order {
		all = append(all, e.families[name].samples...)
	}
	return all
}
