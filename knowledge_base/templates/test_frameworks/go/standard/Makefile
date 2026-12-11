# One entry point for the whole suite (go test exits non-zero on failure).
#
#   make deps      fetch the pinned test dependencies (writes go.sum)
#   make test      unit tests and godog feature tests, with the race detector
#   make coverage  coverage profile and per-function summary

GODOG_VERSION := v0.14.1

deps:
	go get github.com/cucumber/godog@$(GODOG_VERSION)
	go mod tidy

test:
	go vet ./...
	go test -race -count=1 ./...

coverage:
	go test -count=1 -coverprofile=coverage.out -coverpkg=./... ./...
	go tool cover -func=coverage.out

.PHONY: deps test coverage
