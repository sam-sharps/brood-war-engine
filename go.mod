module brood-war-engine

go 1.25.0

require github.com/icza/screp v1.13.4

require (
	github.com/icza/gox v0.2.14 // indirect
	golang.org/x/text v0.41.0 // indirect
)

replace github.com/icza/screp => ./third_party/screp

ignore ./artifacts
